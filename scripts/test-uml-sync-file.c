/* Standalone UML guest-kernel test. No GPU, renderer or root required.
 * A socketpair models the local end of a vtest lease. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
/* The guest kernel is newer than Bookworm's libc headers. */
#ifndef SO_PASSRIGHTS
#define SO_PASSRIGHTS 83
#endif
#define WRAP _IO('U',0xf0)
#define UNWRAP _IO('U',0xf1)
#define REQUIRE(expr) do { if (!(expr)) { fprintf(stderr,"uml-sync-file %s:%d %s (errno=%d)\n", \
    __func__,__LINE__,#expr,errno); exit(1); } } while (0)
static int ctl;
static int count_fds(void) {
    DIR *d=opendir("/proc/self/fd");
    REQUIRE(d);
    int n=0;
    while (readdir(d)) ++n;
    closedir(d);
    return n;
}
static int checked_fd(int fd) {
    REQUIRE(fd>=0);
    int flags=fcntl(fd,F_GETFD);
    REQUIRE(flags>=0 && (flags&FD_CLOEXEC));
    return fd;
}
static int create_sync(int *peer,int early) {
    int pair[2];
    REQUIRE(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
    if (early) REQUIRE(send(pair[1],"\1",1,MSG_NOSIGNAL)==1);
    int sync=checked_fd(ioctl(ctl,WRAP,pair[0]));
    close(pair[0]);
    *peer=pair[1];
    return sync;
}
static void expect_status(int fd,unsigned count,int expected) {
    struct pollfd poller={fd,POLLIN,0};
    int n=poll(&poller,1,expected ? 4000 : 0);
    REQUIRE(n==(expected!=0));
    REQUIRE(poller.revents==(expected ? POLLIN : 0));
    struct sync_file_info info={0};
    REQUIRE(!ioctl(fd,SYNC_IOC_FILE_INFO,&info));
    REQUIRE(info.num_fences==count && info.status==expected);
    struct sync_fence_info fences[2]={0};
    info.sync_fence_info=(uintptr_t)fences;
    REQUIRE(!ioctl(fd,SYNC_IOC_FILE_INFO,&info));
    REQUIRE(info.num_fences==count && info.status==expected);
    for (unsigned i=0;i<count;++i) {
        REQUIRE(!strcmp(fences[i].driver_name,"uml-sync"));
        if (expected) REQUIRE(fences[i].status==expected && fences[i].timestamp_ns>0);
    }
}
static void peer_closed(int peer) {
    struct pollfd p={peer,POLLIN,0};
    REQUIRE(poll(&p,1,4000)==1 && (p.revents&(POLLIN|POLLHUP)));
    char b;
    int n=recv(peer,&b,1,MSG_DONTWAIT);
    REQUIRE(!n || (n<0 && errno==ECONNRESET));
    close(peer);
}
static int pass_fd(int channel,int fd) {
    union { struct cmsghdr h; char bytes[CMSG_SPACE(sizeof(int))]; } control={0};
    uint8_t b=0;
    struct iovec io={&b,1};
    struct msghdr m={.msg_iov=&io,.msg_iovlen=1,.msg_control=control.bytes,.msg_controllen=sizeof(control.bytes)};
    if (fd>=0) {
        struct cmsghdr *c=CMSG_FIRSTHDR(&m);
        c->cmsg_level=SOL_SOCKET; c->cmsg_type=SCM_RIGHTS; c->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c),&fd,sizeof(fd));
        return sendmsg(channel,&m,MSG_NOSIGNAL)==1 ? 0 : -1;
    }
    REQUIRE(recvmsg(channel,&m,MSG_CMSG_CLOEXEC)==1 && !(m.msg_flags&MSG_CTRUNC));
    struct cmsghdr *c=CMSG_FIRSTHDR(&m);
    REQUIRE(c && c->cmsg_level==SOL_SOCKET && c->cmsg_type==SCM_RIGHTS && c->cmsg_len==CMSG_LEN(sizeof(int)));
    memcpy(&fd,CMSG_DATA(c),sizeof(fd));
    return checked_fd(fd);
}
/* Only the dedicated completion stream is reserved for byte messages.
 * Test SCM_RIGHTS admission with a regular fd, separate from the sync_file
 * handed to a consumer over an ordinary socket in cross_process(). */
static void completion_stream(void) {
    int pair[2];
    REQUIRE(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
    int file=checked_fd(open("/dev/null",O_RDONLY|O_CLOEXEC));
    REQUIRE(!pass_fd(pair[1],file));
    REQUIRE(ioctl(ctl,WRAP,pair[0])==-1 && errno==EINVAL);
    close(pass_fd(pair[0],-1));
    int copy=dup(pair[0]); REQUIRE(copy>=0);
    int sync=checked_fd(ioctl(ctl,WRAP,pair[0]));
    close(pair[0]);
    REQUIRE(pass_fd(pair[1],file)==-1 && errno==EPERM);
    int on=1;
    REQUIRE(!setsockopt(copy,SOL_SOCKET,SO_PASSRIGHTS,&on,sizeof(on)));
    close(copy);
    REQUIRE(pass_fd(pair[1],file)==-1 && errno==EPERM);
    int stream=checked_fd(ioctl(ctl,UNWRAP,sync));
    REQUIRE(!setsockopt(stream,SOL_SOCKET,SO_PASSRIGHTS,&on,sizeof(on)));
    REQUIRE(pass_fd(pair[1],file)==-1 && errno==EPERM);
    expect_status(sync,1,0);
    REQUIRE(send(pair[1],"\1",1,MSG_NOSIGNAL)==1);
    expect_status(sync,1,1);
    close(sync);
    REQUIRE(pass_fd(pair[1],file)==-1 && errno==EPERM);
    close(file); close(stream); peer_closed(pair[1]);
}
static void cross_process(void) {
    int pair[2];
    REQUIRE(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
    pid_t child=fork();
    REQUIRE(child>=0);
    if (!child) {
        close(pair[0]);
        int fd=pass_fd(pair[1],-1);
        int copy=dup(fd); REQUIRE(copy>=0);
        close(fd); close(pair[1]);
        expect_status(copy,1,0);
        int stream=checked_fd(ioctl(ctl,UNWRAP,copy));
        REQUIRE(send(stream,"a",1,MSG_NOSIGNAL)==1);
        close(stream);
        expect_status(copy,1,1);
        stream=checked_fd(ioctl(ctl,UNWRAP,copy));
        close(copy);
        REQUIRE(send(stream,"b",1,MSG_NOSIGNAL)==1);
        close(stream); close(ctl);
        _exit(0);
    }
    close(pair[1]);
    int peer,fd=create_sync(&peer,0);
    REQUIRE(!pass_fd(pair[0],fd));
    close(fd); close(pair[0]);
    char msg;
    REQUIRE(recv(peer,&msg,1,0)==1 && msg=='a');
    REQUIRE(send(peer,"\1",1,MSG_NOSIGNAL)==1);
    REQUIRE(recv(peer,&msg,1,0)==1 && msg=='b');
    int status;
    REQUIRE(waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status));
    peer_closed(peer);
}
static void test_merge(void) {
    int a,b;
    int first=create_sync(&a,0),second=create_sync(&b,0);
    struct sync_merge_data merge={.name="uml-merge",.fd2=second,.fence=-1};
    REQUIRE(!ioctl(first,SYNC_IOC_MERGE,&merge));
    int combined=checked_fd(merge.fence);
    expect_status(combined,2,0);
    REQUIRE(ioctl(ctl,UNWRAP,combined)==-1 && errno==EINVAL);
    REQUIRE(send(b,"\1",1,MSG_NOSIGNAL)==1);
    expect_status(second,1,1);
    expect_status(combined,2,0);
    close(first); close(second);
    REQUIRE(send(a,"\1",1,MSG_NOSIGNAL)==1);
    expect_status(combined,2,1);
    close(combined); peer_closed(a); peer_closed(b);
}
static void test_errors(void) {
    REQUIRE(ioctl(ctl,WRAP,-1)==-1 && errno==EBADF);
    REQUIRE(ioctl(ctl,WRAP,ctl)==-1 && errno==EINVAL);
    REQUIRE(ioctl(ctl,UNWRAP,ctl)==-1 && errno==EINVAL);
    REQUIRE(ioctl(ctl,_IO('U',0xee),0)==-1 && errno==ENOTTY);
    int dgram=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC,0);
    REQUIRE(dgram>=0 && ioctl(ctl,WRAP,dgram)==-1 && errno==EINVAL);
    close(dgram);
    int peer,fd=create_sync(&peer,0);
    REQUIRE(send(peer,"\2",1,MSG_NOSIGNAL)==1);
    expect_status(fd,1,-EIO);
    close(fd); peer_closed(peer);
    fd=create_sync(&peer,0);
    close(peer);
    expect_status(fd,1,-EIO);
    close(fd);
}
static void stress(void) {
    enum { BATCH=32, ROUNDS=32 };
    int peers[BATCH],fds[BATCH];
    for (int r=0;r<ROUNDS;++r) {
        for (int i=0;i<BATCH;++i) fds[i]=create_sync(&peers[i],i%4==0);
        for (int i=BATCH-1;i>=0;--i) {
            if (i%4==1 || i%4==2) REQUIRE(send(peers[i],"\1",1,MSG_NOSIGNAL)==1);
            if (i%4<2) expect_status(fds[i],1,1);
            /* Also drop while notification work is pending, and drop a
             * live fence that never receives any completion byte. */
            close(fds[i]);
        }
        for (int i=0;i<BATCH;++i) peer_closed(peers[i]);
    }
    printf("uml-sync-file stress passed, %u leases released\n",BATCH*ROUNDS);
}
int main(void) {
    alarm(60);
    ctl=open("/dev/uml-sync",O_RDWR|O_CLOEXEC);
    if (ctl<0 && (errno==ENOENT || errno==ENODEV)) { puts("SKIP /dev/uml-sync unavailable"); return 77; }
    REQUIRE(ctl>=0);
    int before=count_fds();
    completion_stream();
    puts("uml-sync-file byte-only stream passed, prequeued rights, dup and UNWRAP checked");
    cross_process();
    puts("uml-sync-file FILE_INFO, poll, dup, SCM_RIGHTS and UNWRAP passed");
    test_merge();
    puts("uml-sync-file MERGE passed, two independent timelines completed in reverse order");
    test_errors();
    puts("uml-sync-file bad requests, malformed completion and EOF passed");
    stress();
    REQUIRE(count_fds()==before);
    close(ctl);
    puts("uml-sync-file PASS, no guest fd growth");
    return 0;
}
