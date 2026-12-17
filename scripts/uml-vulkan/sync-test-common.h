/* Shared by independent process tests for external VkSemaphore and VkFence. */
#include <vulkan/vulkan.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#define FAIL(...) do { fprintf(stderr,"sync-test:%d ",__LINE__); fprintf(stderr,__VA_ARGS__); fputc('\n',stderr); return 1; } while(0)
#define CHECK(expr) do { VkResult r_=(expr); if (r_) FAIL("%s returned %d",#expr,r_); } while (0)
static bool ready_fd(int fd,int timeout) {
    struct pollfd p={fd,POLLIN,0};
    return poll(&p,1,timeout)==1 && p.revents==POLLIN;
}
#ifndef UML_SYNC_LEASE_TEST
static int pass_fd(int channel, int fd) {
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
    if (recvmsg(channel,&m,MSG_CMSG_CLOEXEC)!=1) return -1;
    struct cmsghdr *c=CMSG_FIRSTHDR(&m);
    if (!c || c->cmsg_level!=SOL_SOCKET || c->cmsg_type!=SCM_RIGHTS || c->cmsg_len!=CMSG_LEN(sizeof(int))) return -1;
    memcpy(&fd,CMSG_DATA(c),sizeof(fd));
    return fd;
}
#include <sys/ioctl.h>
#include <linux/sync_file.h>
static bool verify_sync_file(int fd) {
    if (!ready_fd(fd,3000)) return false;
    struct sync_file_info file={0};
    if (!ioctl(fd,SYNC_IOC_FILE_INFO,&file)) {
        printf("guest sync_file status=%d fences=%u\n",file.status,file.num_fences);
        return file.status==1 && file.num_fences>0;
    }
    const char *required=getenv("UML_SYNC_REQUIRE_NATIVE");
    puts("guest poll proxy, no sync_file ioctl");
    return !required || strcmp(required,"1");
}
#endif
