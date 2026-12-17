/* The handle crosses an Android UNIX socket, never the guest TCP stream. */
#include <android/hardware_buffer.h>
#include "uml-scanout-limits.h"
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
static bool uml_send_metadata(int socket_fd, const void *header, size_t size, uint64_t id, int retired, int fence)
{
   int fds[] = {retired, fence};
   size_t bytes = fence < 0 ? sizeof(int) : sizeof(fds);
   union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(fds))]; } buf = {0};
   /* Fixed length keeps recvmsg from consuming the next AHB's SCM_RIGHTS. */
   uint32_t words[7] = {0};
   if (size != 16 && size != sizeof(words)) return false;
   memcpy(words, header, size);
   struct iovec iov[] = {{words, sizeof(words)}, {&id, sizeof(id)}};
   struct msghdr msg = {.msg_iov=iov, .msg_iovlen=2};
   if (retired < 0) return sendmsg(socket_fd, &msg, MSG_NOSIGNAL) == 36;
   msg.msg_control = buf.data;
   msg.msg_controllen = CMSG_SPACE(bytes);
   struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
   c->cmsg_level = SOL_SOCKET;
   c->cmsg_type = SCM_RIGHTS;
   c->cmsg_len = CMSG_LEN(bytes);
   memcpy(CMSG_DATA(c), fds, bytes);
   return sendmsg(socket_fd, &msg, MSG_NOSIGNAL) == 36;
}

/* Registration is scoped to the socket, never the guest. Both ends update
 * their MRU lists only on a successful ack. Eventfds stay per submission:
 * a late release after eviction cannot retire another use of the same ID. */
#include <dlfcn.h>
#ifndef UML_TEST_ID
static uint64_t uml_frame_id(AHardwareBuffer *buffer)
{
   typedef int (*get_id_fn)(const AHardwareBuffer *, uint64_t *);
   static get_id_fn get_id;
   static bool loaded;
   if (!loaded) {
      get_id = (get_id_fn)dlsym(RTLD_DEFAULT, "AHardwareBuffer_getId");
      loaded = true;
   }
   uint64_t id = 0;
   return get_id && !get_id(buffer, &id) ? id : 0;
}
#endif
struct uml_registration { uint64_t id; unsigned pixels; };

static bool uml_send_buffer(AHardwareBuffer *buffer, uint32_t *header, size_t size, int *retired, int fence)
{
   static int fd = -1;
   static struct uml_registration entries[8];
   static size_t count;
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
   if (fd < 0) {
      count = 0;
      fd = uml_frame_socket();
   }
   if (fd < 0) return false;
   if (retired) {
      *retired = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
      if (*retired < 0) return false;
      header[3] |= 4u | (fence >= 0 ? 2u : 0u);
   }
   uint64_t id = retired ? uml_frame_id(buffer) : 0;
   unsigned pixels = header[1] * ((header[3] & 8) ? ((header[2] + 15) & ~15u) : header[2]);
   size_t index = 0;
   while (index < count && entries[index].id != id) index++;
   bool cached = id && index < count;
   if (id) header[3] |= cached ? 32u : 16u;
   uint8_t accepted;
   if (uml_send_metadata(fd, header, size, id, retired ? *retired : -1, fence) &&
       (cached || !AHardwareBuffer_sendHandleToUnixSocket(buffer, fd)) &&
       recv(fd, &accepted, 1, 0) == 1) {
      if (accepted == 1) {
         if (id) {
            if (index == 8) index--;
            memmove(entries + 1, entries, index * sizeof(*entries));
            entries[0] = (struct uml_registration){id, pixels};
            if (!cached && count < 8) count++;
            unsigned total = 0;
            for (size_t i = 0; i < count; i++) {
               total += entries[i].pixels;
               if (total > uml_scanout_cache_pixels(pixels)) { count = i; break; }
            }
         }
         return true;
      }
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
