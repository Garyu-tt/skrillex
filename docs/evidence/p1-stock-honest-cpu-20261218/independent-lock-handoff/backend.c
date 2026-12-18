#define _GNU_SOURCE
#include "replay_disk_file.h"
#include <string.h>
int main(int argc, char **argv) {
    if (argc != 2) return 64;
    uint64_t size = 0;
    int fd = replay_disk_file_open(argv[1], 1, 512, &size);
    if (fd < 0) {
        printf("{\"opened\":false,\"errno\":%d}\n", errno);
        return 2;
    }
    printf("{\"opened\":true,\"size\":%llu}\n", (unsigned long long)size);
    fflush(stdout);
    char command;
    if (read(STDIN_FILENO, &command, 1) != 1) { close(fd); return 65; }
    const unsigned char marker = 0x7d;
    if (pwrite(fd, &marker, 1, (off_t)size - 1) != 1 || fsync(fd)) {
        close(fd); return 66;
    }
    return close(fd) ? 67 : 0;
}
