/* Read-only consumer for QPP binary value files and their JSON metadata. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int open_signal(const char *mount, const char *path, bool metadata)
{
    char full[PATH_MAX];
    const char *leaf = strrchr(path, '/');
    leaf = leaf ? leaf + 1 : path;
    int n = snprintf(full, sizeof(full), "%s/%.*s%s%s%s", mount,
                     (int)(leaf - path), path, metadata ? "." : "", leaf,
                     metadata ? ".metadata" : "");
    if (n < 0 || (size_t)n >= sizeof(full)) {
        fprintf(stderr, "Path too long for %s\n", path);
        return -1;
    }
    int fd = open(full, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        perror(full);
    return fd;
}

static ssize_t read_once(int fd, void *data, size_t size)
{
    ssize_t n;
    do {
        n = read(fd, data, size);
    } while (n < 0 && errno == EINTR);
    return n;
}

static int metadata(const char *mount, const char *path, bool first)
{
    int fd = open_signal(mount, path, true);
    if (fd < 0)
        return -1;
    printf("%s\"%s\":", first ? "" : ",", path);
    char block[4096];
    ssize_t n;
    size_t total = 0;
    while ((n = read_once(fd, block, sizeof(block))) > 0) {
        if (fwrite(block, 1, (size_t)n, stdout) != (size_t)n) {
            close(fd);
            return -1;
        }
        total += (size_t)n;
    }
    if (n < 0)
        perror(path);
    if (!total)
        fprintf(stderr, "Empty metadata for %s\n", path);
    close(fd);
    return n < 0 || !total ? -1 : 0;
}

/* QPP requires one atomic read. An extra byte detects an oversized value. */
static int sample(const char *mount, const char *path, void *out, size_t width, bool boolean)
{
    unsigned char data[9];
    int fd = open_signal(mount, path, false);
    if (fd < 0)
        return -1;
    ssize_t n = read_once(fd, data, width + 1);
    if (n < 0)
        perror(path);
    else if ((size_t)n != width)
        fprintf(stderr, "%s: expected %zu bytes, read %zd\n", path, width, n);
    close(fd);
    if (n != (ssize_t)width)
        return -1;
    if (boolean && data[0] > 1) {
        fprintf(stderr, "%s: invalid boolean value\n", path);
        return -1;
    }
    memcpy(out, data, width);
    return 0;
}

#define PRINT_VALUE(x) _Generic((x), \
    bool: printf("%s", (x) ? "true" : "false"), \
    float: printf("%.9g", (double)(x)), double: printf("%.17g", (double)(x)), \
    uint8_t: printf("%ju", (uintmax_t)(x)), uint16_t: printf("%ju", (uintmax_t)(x)), \
    uint32_t: printf("%ju", (uintmax_t)(x)), uint64_t: printf("%ju", (uintmax_t)(x)), \
    default: printf("%jd", (intmax_t)(x)))

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3 ||
        (strcmp(argv[1], "--metadata") && strcmp(argv[1], "--read"))) {
        fprintf(stderr, "usage: %s --metadata|--read [QPP mount]\n", argv[0]);
        return EXIT_FAILURE;
    }
    const char *mount = argc == 3 ? argv[2] : "/dev/qpp";
    if (!strcmp(argv[1], "--metadata")) {
        static const char *const paths[] = {
#define READ_SIGNAL(name, path, datatype, type, width) path,
#include "bindings.h"
#undef READ_SIGNAL
        };
        fputs("{\"format\":\"qpp-metadata-v1\",\"signals\":{", stdout);
        for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
            /* Multiple dashboard fields can use the same physical signal. */
            size_t j = 0;
            while (j < i && strcmp(paths[j], paths[i]))
                ++j;
            if (j == i && metadata(mount, paths[i], i == 0))
                return EXIT_FAILURE;
        }
        puts("}}");
    } else {
        /* QPP validates the declared datatype at open, even for equal-width types. */
#define READ_SIGNAL(name, path, datatype, type, width) do { \
        _Static_assert(sizeof(type) == width && width <= 8, "Unexpected QPP type size"); \
        type value; \
        if (sample(mount, path "?datatype=" datatype, &value, width, \
                   _Generic((value), bool: true, default: false))) return EXIT_FAILURE; \
        printf("%s = ", name); \
        PRINT_VALUE(value); \
        putchar('\n'); \
    } while (0);
#include "bindings.h"
#undef READ_SIGNAL
    }
    return fflush(stdout) == 0 && !ferror(stdout) ? EXIT_SUCCESS : EXIT_FAILURE;
}
