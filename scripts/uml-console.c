#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef UML_STDIN_GRACE_MS
#define UML_STDIN_GRACE_MS 30000
#endif

static volatile sig_atomic_t child_pid;
static volatile sig_atomic_t received_signal;

static int wake_pipe[2] = {-1, -1};

static void notify_poll(int signo) {
    (void)signo;
    int saved = errno;
    if (wake_pipe[1] >= 0) (void)write(wake_pipe[1], "!", 1);
    errno = saved;
}

static void forward_signal(int signal_number) {
    received_signal = signal_number;
    notify_poll(signal_number);
    if (child_pid > 0) kill(-child_pid, signal_number);
}

static long long monotonic_milliseconds(void) {
    struct timespec value;
    if (clock_gettime(CLOCK_MONOTONIC, &value) != 0) return 0;
    return (long long)value.tv_sec * 1000 + value.tv_nsec / 1000000;
}

static int write_fully(int fd, const unsigned char *buffer, size_t length) {
    size_t offset = 0;
    while (offset < length) {
        ssize_t written = write(fd, buffer + offset, length - offset);
        if (written > 0) {
            offset += (size_t)written;
            continue;
        }
        if (written < 0 && errno == EINTR) continue;
        return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "uml-console: expected kernel executable and arguments\n");
        return 2;
    }

    int notified = pipe2(wake_pipe, O_NONBLOCK | O_CLOEXEC) == 0;
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = forward_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGHUP, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    action.sa_handler = notify_poll;
    action.sa_flags = SA_NOCLDSTOP;
    if (sigaction(SIGCHLD, &action, NULL) < 0) notified = 0;

    int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) {
        fprintf(stderr, "uml-console: cannot create a console PTY: %s\n", strerror(errno));
        if (master >= 0) close(master);
        return 126;
    }
    char *slave_path = ptsname(master);
    if (slave_path == NULL) {
        fprintf(stderr, "uml-console: cannot find the console PTY slave: %s\n", strerror(errno));
        close(master);
        return 126;
    }
    int slave = open(slave_path, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (slave < 0) {
        fprintf(stderr, "uml-console: cannot open the console PTY slave: %s\n", strerror(errno));
        close(master);
        return 126;
    }
    struct winsize size = {.ws_row = 24, .ws_col = 80};
    ioctl(slave, TIOCSWINSZ, &size);

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "uml-console: cannot start UML: %s\n", strerror(errno));
        close(slave);
        close(master);
        return 126;
    }
    if (pid == 0) {
        if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0 ||
            dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0) {
            fprintf(stderr, "uml-console: cannot attach UML to the console PTY: %s\n", strerror(errno));
            _exit(126);
        }
        close(slave);
        close(master);
        execv(argv[1], &argv[1]);
        fprintf(stderr, "uml-console: cannot execute UML kernel: %s\n", strerror(errno));
        _exit(127);
    }

    child_pid = pid;
    close(slave);
    int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0) fcntl(master, F_SETFL, flags | O_NONBLOCK);

    signal(SIGPIPE, SIG_IGN);
    unsigned char buffer[8192], input[8192];
    // Android sends a big-endian byte count followed by raw input. Zero means
    // two unsigned shorts (columns, rows). Never parse terminal escape sequences.
    unsigned char frames[16384];
    size_t start = 0, end = 0, length = 0, sent = 0;
    int input_closed = 0, output_closed = 0, hung_up = 0;
    long long deadline = 0;
    int child_status = 0;
    int check_child = 1;
    for (;;) {
        pid_t waited = 0;
        if (check_child || !notified) {
            do waited = waitpid(pid, &child_status, WNOHANG); while (waited < 0 && errno == EINTR);
            check_child = 0;
        }
        if (waited == pid) {
            child_pid = 0;
            // Drain the child's last output even if waitpid won the race with poll.
            ssize_t n;
            while (!hung_up && !output_closed && (n = read(master, buffer, sizeof(buffer))) > 0) {
                if (write_fully(STDOUT_FILENO, buffer, (size_t)n) < 0) break;
            }
            break;
        }
        if (waited < 0 && errno != EINTR) return 1;
        long long now = 0;
        if (deadline || received_signal) {
            now = monotonic_milliseconds();
            if (!deadline) deadline = now + 5000;
        }
        if (deadline && now >= deadline) {
            if (received_signal) kill(-pid, SIGKILL);
            else forward_signal(SIGTERM);
            deadline = now + 5000;
        }
        while (!length && !input_closed && end - start >= sizeof(uint32_t)) {
            uint32_t header;
            memcpy(&header, frames + start, sizeof(header));
            size_t bytes = header ? ntohl(header) : 4;
            if (bytes > sizeof(input)) {
                input_closed = 1;
                forward_signal(SIGTERM);
                break;
            }
            if (end - start < sizeof(header) + bytes) break;
            start += sizeof(header);
            if (header) {
                memcpy(input, frames + start, bytes);
                length = bytes;
            } else {
                size.ws_col = (frames[start] << 8) | frames[start + 1];
                size.ws_row = (frames[start + 2] << 8) | frames[start + 3];
                if (size.ws_col && size.ws_row) ioctl(master, TIOCSWINSZ, &size);
            }
            start += bytes;
        }
        int pending = length != 0;
        struct pollfd fds[] = {
            { .fd = hung_up ? -1 : master, .events = POLLIN | (pending ? POLLOUT : 0) },
            // Even with a partially sent frame, keep observing pipe HUP after PTY loss.
            { .fd = (input_closed || (pending && !hung_up)) ? -1 : STDIN_FILENO, .events = hung_up ? 0 : POLLIN },
            { .fd = wake_pipe[0], .events = POLLIN },
        };
        int timeout = deadline ? (int)(deadline - now) : -1;
        if (!notified && (timeout < 0 || timeout > 250)) timeout = 250;
        if (poll(fds, 3, timeout) < 0) {
            if (errno != EINTR) forward_signal(SIGTERM);
            continue;
        }
        if (fds[2].revents & POLLIN) {
            (void)read(wake_pipe[0], buffer, sizeof(buffer));
            check_child = 1;
        }
        if (hung_up && (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL))) {
            input_closed = 1;
            if (!deadline) deadline = monotonic_milliseconds() + UML_STDIN_GRACE_MS;
            continue;
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = read(master, buffer, sizeof(buffer));
            // This relay owns one slave for the lifetime of the session.
            // Keep draining its tail, then monitor the child and parent pipe.
            if (!n || (n < 0 && (errno == EIO || (errno == EAGAIN &&
                (fds[0].revents & (POLLHUP | POLLERR)))))) {
                hung_up = 1;
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n > 0 && !output_closed && write_fully(STDOUT_FILENO, buffer, (size_t)n) < 0) {
                output_closed = 1;
                forward_signal(SIGTERM);
            }
        }
        if (fds[0].revents & (POLLHUP | POLLERR)) continue;
        if (pending && (fds[0].revents & POLLOUT)) {
            ssize_t n = write(master, input + sent, length - sent);
            if (n > 0) sent += (size_t)n;
            else if (n < 0 && errno != EINTR && errno != EAGAIN) forward_signal(SIGTERM);
            if (sent == length) length = sent = 0;
        }
        if (!(fds[1].revents & (POLLIN | POLLHUP | POLLERR))) continue;
        if (start) {
            if (end > start) memmove(frames, frames + start, end - start);
            end -= start;
            start = 0;
        }
        ssize_t count = read(STDIN_FILENO, frames + end, sizeof(frames) - end);
        if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (count <= 0) {
            input_closed = 1;
            input[0] = 4;
            length = 1;
            if (!deadline) deadline = monotonic_milliseconds() + UML_STDIN_GRACE_MS;
        } else {
            end += (size_t)count;
        }
    }
    close(master);
    if (WIFEXITED(child_status)) return WEXITSTATUS(child_status);
    if (WIFSIGNALED(child_status)) return 128 + WTERMSIG(child_status);
    return received_signal ? 128 + received_signal : 1;
}
