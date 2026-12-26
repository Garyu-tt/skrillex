/* SPDX-License-Identifier: GPL-3.0-or-later */
/* x86-64 program for the runtime differential test: its output under
 * skrillex-run must equal its output on an x86-64 processor. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d errno %d\n", __LINE__, errno); return 1; } } while (0)

static int compare(const void *a, const void *b) {
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

int main(int argc, char **argv) {
    printf("argc=%d argv1=%s env=%s\n", argc, argc > 1 ? argv[1] : "-",
           getenv("SKRT") ? getenv("SKRT") : "-");

    /* Integer, sorting and floating point. */
    uint32_t *v = malloc(1u << 20), s = 1;
    for (int i = 0; i < (1 << 18); ++i) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; v[i] = s; }
    qsort(v, 1 << 18, 4, compare);
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < (1 << 18); i += 97) h = (h ^ v[i]) * 1099511628211ull;
    double d = 0; float f = 1;
    for (int i = 1; i < 20000; ++i) { d += sqrt((double)i) / i; f += f / (float)(i + 1); }
    printf("sort=%016llx fp=%.10f %.6f\n", (unsigned long long)h, d, f);

    /* Files and directories. */
    char dir[] = "/tmp/skrtXXXXXX", path[128], other[128];
    CHECK(mkdtemp(dir));
    snprintf(path, sizeof path, "%s/a", dir);
    snprintf(other, sizeof other, "%s/b", dir);
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    CHECK(fd >= 0 && write(fd, "0123456789", 10) == 10);
    struct stat st;
    CHECK(!fstat(fd, &st));
    printf("size=%lld mode=%o regular=%d\n", (long long)st.st_size,
           (unsigned)(st.st_mode & 0777), S_ISREG(st.st_mode));
    CHECK(!rename(path, other) && stat(path, &st) == -1 && errno == ENOENT);
    CHECK(open(other, O_RDONLY | O_DIRECTORY) == -1 && errno == ENOTDIR);
    DIR *list = opendir(dir);
    CHECK(list);
    struct dirent *e;
    int entries = 0;
    while ((e = readdir(list))) entries += e->d_name[0] != '.';
    closedir(list);
    printf("entries=%d\n", entries);

    /* A file mapping shared with the file. */
    char *m = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(m != MAP_FAILED);
    m[0] = 'X';
    char back[11] = {0};
    CHECK(pread(fd, back, 10, 0) == 10);
    printf("mapped=%s\n", back);
    CHECK(!munmap(m, 4096) && !close(fd) && !unlink(other) && !rmdir(dir));

    /* Anonymous memory: grow, protect, release. */
    char *a = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(a != MAP_FAILED);
    memset(a, 5, 1 << 20);
    a = mremap(a, 1 << 20, 8 << 20, MREMAP_MAYMOVE);
    CHECK(a != MAP_FAILED && a[(1 << 20) - 1] == 5 && a[(8 << 20) - 1] == 0);
    CHECK(!mprotect(a, 4096, PROT_READ));
    printf("remap ok\n");

    /* Processes: a pipe between parent and child, and protection faults. */
    int p[2];
    CHECK(!pipe(p));
    fflush(stdout);
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        close(p[0]);
        a[4096] = 9; /* private to the child */
        CHECK(write(p[1], "from child", 10) == 10);
        _exit(7);
    }
    close(p[1]);
    char message[32] = {0};
    CHECK(read(p[0], message, sizeof message - 1) == 10);
    int status = 0;
    CHECK(waitpid(child, &status, 0) == child);
    printf("child said '%s' status=%d parent sees %d\n", message, WEXITSTATUS(status), a[4096]);
    fflush(stdout);
    child = fork();
    CHECK(child >= 0);
    if (!child) { *(volatile char *)a = 1; _exit(0); }
    CHECK(waitpid(child, &status, 0) == child);
    printf("write to read-only page: %s\n",
           WIFEXITED(status) && !WEXITSTATUS(status) ? "allowed" : "stopped");

    /* Executing another program replaces this one. */
    fflush(stdout);
    if (argc > 2) { execl("/bin/sh", "sh", "-c", "echo exec ok", (char *)NULL); CHECK(0); }
    return 3;
}
