/* The handle crosses an Android UNIX socket, never the guest TCP stream. */
#include <android/hardware_buffer.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/socket.h>

static int uml_frame_socket(void)
{
   const char *path = getenv("UML_DISPLAY_SOCKET");
   struct sockaddr_un addr = {.sun_family = AF_UNIX};
   if (!path || *path != '/' || strlen(path) >= sizeof(addr.sun_path)) return -1;
   strcpy(addr.sun_path, path);
   int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
   if (fd < 0) return -1;
   struct timeval timeout = {.tv_sec = 4};
   if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
       setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
       connect(fd, (struct sockaddr *)&addr, sizeof(addr))) {
      close(fd);
      return -1;
   }
   return fd;
}

#include <sys/eventfd.h>

/* One eventfd per lease, followed by the optional producer sync_file. Both
 * stay on the same-UID Android socket. Never put an fd on the UML stream. */
static bool uml_send_sync(int socket_fd, int retired, int fence)
{
   int fds[] = {retired, fence};
   size_t bytes = fence < 0 ? sizeof(int) : sizeof(fds);
   union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(fds))]; } buf = {0};
   uint8_t version = 1;
   struct iovec iov = {&version, 1};
   struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = buf.data,
                        .msg_controllen = CMSG_SPACE(bytes)};
   struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
   c->cmsg_level = SOL_SOCKET;
   c->cmsg_type = SCM_RIGHTS;
   c->cmsg_len = CMSG_LEN(bytes);
   memcpy(CMSG_DATA(c), fds, bytes);
   return sendmsg(socket_fd, &msg, MSG_NOSIGNAL) == 1;
}

static bool uml_send_buffer(AHardwareBuffer *buffer, uint32_t *header, size_t size, int *retired, int fence)
{
   static int fd = -1;
   /* The receiver expires idle connections after 30 s. Reconnect before
    * exporting the first frame of a restored background window. */
   if (fd >= 0) {
      uint8_t byte;
      ssize_t n = recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
      if (n >= 0 || (errno != EAGAIN && errno != EINTR)) {
         close(fd);
         fd = -1;
      }
   }
   if (fd < 0) fd = uml_frame_socket();
   if (fd < 0) return false;
   if (retired) {
      *retired = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
      if (*retired < 0) return false;
      header[3] |= 4u | (fence >= 0 ? 2u : 0u);
   }
   uint8_t accepted;
   if (send(fd, header, size, MSG_NOSIGNAL) == (ssize_t)size &&
       (!retired || uml_send_sync(fd, *retired, fence)) &&
       !AHardwareBuffer_sendHandleToUnixSocket(buffer, fd) &&
       recv(fd, &accepted, 1, 0) == 1) {
      if (accepted == 1) return true;
   } else {
      close(fd);
      fd = -1;
   }
   /* No token returned to the guest, so the compositor cannot attach it.
    * Let VirGL try this resource again after the SHM frame. */
   if (retired) {
      close(*retired);
      *retired = -1;
   }
   return false;
}
