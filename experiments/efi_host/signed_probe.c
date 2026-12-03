/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "signed_probe.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

/* Capture the bounded fixed probe once. Both sbverify and the PE loader
 * consume the same complete, write-sealed file including its certificate. */
FILE *verify_signed_probe(FILE *source, const char *certificate) {
    enum { maximum = 1024 + 65536 };
    unsigned char bytes[maximum + 1];
    size_t size = fread(bytes,1,sizeof bytes,source);
    if (size <= 1024 || size > maximum || ferror(source) || !feof(source)) return NULL;
    int fd = memfd_create("efi-signed-probe",MFD_ALLOW_SEALING);
    if (fd < 0) return NULL;
    if (write(fd,bytes,size) != (ssize_t)size ||
        fcntl(fd,F_ADD_SEALS,F_SEAL_WRITE|F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL) ||
        lseek(fd,0,SEEK_SET) < 0) goto fail;
    char path[64];
    snprintf(path,sizeof path,"/proc/self/fd/%d",fd);
    pid_t child = fork();
    if (child < 0) goto fail;
    if (!child) {
        alarm(10);
        execlp("sbverify","sbverify","--cert",certificate,path,(char *)NULL);
        _exit(127);
    }
    int status;
    pid_t result;
    do { result = waitpid(child,&status,0); } while (result < 0 && errno == EINTR);
    if (result != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) goto fail;
    FILE *snapshot = fdopen(fd,"rb");
    if (snapshot) return snapshot;
fail:
    close(fd);
    return NULL;
}
