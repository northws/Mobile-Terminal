/* Standalone host-test listener. The Android build uses the vtest child. */
#include "protocol.h"
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <sys/wait.h>
static int serve(int client) {
    uint32_t hello[2];
    if (recv(client, hello, sizeof(hello), MSG_WAITALL) != sizeof(hello) ||
        hello[0] != UML_ICD_VERSION || hello[1] != UML_ICD_MAGIC) return 3;
    uml_icd_serve(client, hello[1]);
    return 0;
}
int main(void) {
    struct sockaddr_un addr = {.sun_family=AF_UNIX};
    const char *path = getenv("UML_TEST_SOCKET");
    if (!path || strlen(path) >= sizeof(addr.sun_path)) return 1;
    strcpy(addr.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) || listen(fd, 1)) return 2;
    if (!getenv("UML_TEST_EXTERNAL")) return serve(accept(fd,NULL,NULL));
    int workers=getenv("UML_VK_IMAGE_SYNC_FD") ? 5 : getenv("UML_VK_EXTERNAL_SEMAPHORE") ? 4 : 3;
    /* Mirror vtest's per-connection worker, including the export lease. */
    for (int i=0;i<workers;++i) {
        int client=accept(fd,NULL,NULL);
        if (client<0) return 4;
        pid_t child=fork();
        if (child<0) return 5;
        if (!child) { close(fd); return serve(client); }
        close(client);
    }
    close(fd);
    for (int i=0;i<workers;++i) {
        int status;
        if (wait(&status)<0 || !WIFEXITED(status) || WEXITSTATUS(status)) return 6;
    }
    return 0;
}
