/* Standalone host-test listener. The Android build uses the vtest child. */
#include "protocol.h"
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
int main(void) {
    struct sockaddr_un addr = {.sun_family=AF_UNIX};
    const char *path = getenv("UML_TEST_SOCKET");
    if (!path || strlen(path) >= sizeof(addr.sun_path)) return 1;
    strcpy(addr.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) || listen(fd, 1)) return 2;
    int client = accept(fd, NULL, NULL);
    uint32_t hello[2];
    if (recv(client, hello, sizeof(hello), MSG_WAITALL) != sizeof(hello) ||
        hello[0] != UML_ICD_VERSION || hello[1] != UML_ICD_MAGIC) return 3;
    uml_icd_serve(client, hello[1]);
}
