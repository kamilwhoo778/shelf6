// Test driver for src/extract.c: unpack_cli <folder> <file of the set> <delete: 0|1> [free bytes]
// The password, if any, is taken from $UNPACK_PASSWORD.
#include "app.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

static long long g_free = -1;
long long plat_free_space(const char *path) {
    (void)path;
    return g_free;
}
long long plat_space_reserve(void) { return 0; } // the numbers given on the command line are what is left
// $UNPACK_FAT32=1: the drive is FAT32; $UNPACK_FAT32_LIMIT: a file of this many bytes does not fit it (4 GiB by default)
void plat_fs_info(const char *path, long long *cluster, int *fat32) {
    (void)path;
    *cluster = 4096;
    *fat32 = getenv("UNPACK_FAT32") != NULL;
}
long long plat_fat32_limit(void) {
    const char *v = getenv("UNPACK_FAT32_LIMIT");
    return v ? atoll(v) : 4ll * 1024 * 1024 * 1024;
}
void plat_log(const char *fmt, ...) { (void)fmt; }

int main(int argc, char **argv) {
    if (argc < 4) return 9;
    if (argc > 4) g_free = atoll(argv[4]);
    char key[600], err[400] = "";
    if (!arc_kind(argv[2], key, sizeof key)) {
        printf("not an archive\n");
        return 8;
    }
    int rc = arc_unpack(argv[1], key, getenv("UNPACK_PASSWORD"), atoi(argv[3]), NULL, err, sizeof err);
    printf("%s\n", err);
    return rc;
}
