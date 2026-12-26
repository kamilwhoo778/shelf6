// The end of a package for the PS5.
//
// Such a package ends in a zip whose files are stored as they are, and the console reads that zip before it takes the package. The
// last file in it, config/<content id>/playgo-chunk.crc, has four bytes for every 64 KiB that comes before the zip: their
// checksum. When the console does not get that table from the end, it asks for <content id>.crc beside the package (stream.c), and
// it refuses the package with 80B211CD when the answer is anything else than the table.
#include "app.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    ZIP_END = 22,     // the record that ends a zip, before its comment
    ZIP_ENTRY = 46,   // one file in the zip's list, before its name
    ZIP_LOCAL = 30,   // what stands before a file's own bytes, before its name
    COMMENT_MAX = 65535
};

static uint32_t u16(const uint8_t *p) { return (uint32_t)(p[0] | p[1] << 8); }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

typedef struct {
    uint64_t start, list, end; // where the zip, its list of files and the record that ends it start in the package
    uint32_t files;
} zip;

// 1 when there is a zip at the end of the package, 0 when there is none, -1 when the bytes could not be read.
static int find_zip(pkg_read_fn fn, void *ud, uint64_t size, zip *z) {
    const size_t n = size < ZIP_END + COMMENT_MAX ? (size_t)size : ZIP_END + COMMENT_MAX;
    uint8_t *tail = malloc(n ? n : 1);
    if (!tail || fn(ud, size - n, tail, n)) {
        free(tail);
        return -1;
    }
    int found = 0;
    for (size_t i = n < ZIP_END ? 0 : n - ZIP_END + 1; i-- > 0 && !found;) {
        const uint8_t *e = tail + i;
        if (memcmp(e, "PK\5\6", 4)) continue;
        const uint64_t at = size - n + i, list = u32(e + 12), before = u32(e + 16);
        uint8_t first[4];
        if (!u16(e + 10) || list < ZIP_ENTRY || list + before > at) continue;
        if (fn(ud, at - list, first, sizeof first)) found = -1;
        else if (!memcmp(first, "PK\1\2", 4)) *z = (zip){at - list - before, at - list, at, u16(e + 10)}, found = 1;
    }
    free(tail);
    return found;
}

int pkg_read_end(pkg_read_fn fn, void *ud, uint64_t size, uint64_t *at, uint64_t *len) {
    static const char name[] = "/playgo-chunk.crc";
    const uint32_t name_len = sizeof name - 1;
    zip z;
    *at = *len = 0;
    const int found = find_zip(fn, ud, size, &z);
    if (found <= 0) return found ? PKG_END_FAILED : PKG_END_NONE;
    uint64_t pos = z.list;
    for (uint32_t i = 0; i < z.files && pos + ZIP_ENTRY <= z.end; i++) {
        uint8_t e[ZIP_ENTRY], local[ZIP_LOCAL];
        char last[sizeof name] = "";
        if (fn(ud, pos, e, sizeof e)) return PKG_END_FAILED;
        if (memcmp(e, "PK\1\2", 4)) break;
        const uint64_t named = pos + ZIP_ENTRY + u16(e + 28);
        pos = named + u16(e + 30) + u16(e + 32);
        if (u16(e + 28) < name_len || pos > z.end) continue;
        if (fn(ud, named - name_len, last, name_len)) return PKG_END_FAILED;
        if (strcmp(last, name)) continue;
        const uint64_t head = z.start + u32(e + 42), bytes = u32(e + 24);
        if (u16(e + 10) || !bytes || u32(e + 20) != bytes || head + ZIP_LOCAL > z.list) break; // packed, or not in the zip
        if (fn(ud, head, local, sizeof local)) return PKG_END_FAILED;
        const uint64_t from = head + ZIP_LOCAL + u16(local + 26) + u16(local + 28);
        if (memcmp(local, "PK\3\4", 4) || from + bytes > z.list || bytes > z.start / 65536 * 4 + 4) break; // or larger than one can be
        *at = from, *len = bytes;
        return PKG_END_SUMS;
    }
    return PKG_END_ZIP;
}

int pkg_end_missing(const char *path) {
    pkg_meta m;
    struct stat st;
    uint64_t at, len;
    if (pkg_read_meta(path, &m) || !m.outer) return 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    const int missing = !fstat(fd, &st) && pkg_read_end(pkg_read_fd, &fd, (uint64_t)st.st_size, &at, &len) == PKG_END_NONE;
    close(fd);
    return missing;
}
