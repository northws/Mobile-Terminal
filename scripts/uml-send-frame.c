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

static bool uml_send_frame(AHardwareBuffer *buffer, uint32_t xid, uint32_t w, uint32_t h, uint32_t depth)
{
   static int fd = -1;
   if (fd < 0) fd = uml_frame_socket();
   if (fd < 0) return false;
   const uint32_t header[] = {xid,w,h,depth};
   uint8_t accepted;
   if (send(fd, header, sizeof(header), MSG_NOSIGNAL) == sizeof(header) &&
       !AHardwareBuffer_sendHandleToUnixSocket(buffer, fd) &&
       recv(fd, &accepted, 1, 0) == 1)
      return accepted == 1;
   close(fd);
   fd = -1;
   return false;
}
