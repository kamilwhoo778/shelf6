// Platform layer: PS5 payload (elfldr) and a Linux/host build for testing.
#include "app.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#if defined(__linux__)
#include <sys/vfs.h>
#else
#include <sys/mount.h>
#include <sys/param.h>
#endif
#include <time.h>
#include <unistd.h>

#ifdef __PROSPERO__
typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
int sceKernelDebugOutText(int channel, const char *text);
// weak: on a firmware without it the address is NULL, and the payload still loads.
int sceKernelSetProcessName(const char *name) __attribute__((weak));
#endif

static char g_app_dir[512];
static char g_default_folder[512];
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

// The app was called TorBox for PS5: its data (sign-ins, queue, settings) moves to the new folder once.
// If the move fails, the old folder stays in use, so nothing is lost.
static void adopt_old_dir(const char *old) {
    struct stat st;
    if (stat(g_app_dir, &st) == 0 || stat(old, &st) != 0) return;
    if (rename(old, g_app_dir) != 0) snprintf(g_app_dir, sizeof g_app_dir, "%s", old);
}

void plat_init(void) {
#ifdef __PROSPERO__
    snprintf(g_app_dir, sizeof g_app_dir, "/data/shelf6-manager");
    snprintf(g_default_folder, sizeof g_default_folder, "/data/shelf6-downloads");
#else
    const char *dir = getenv("TORBOX_APP_DIR");
    const char *dl = getenv("TORBOX_DOWNLOADS");
    snprintf(g_app_dir, sizeof g_app_dir, "%s", dir ? dir : "./shelf6-data");
    snprintf(g_default_folder, sizeof g_default_folder, "%s", dl ? dl : "./shelf6-data/downloads");
    const char *old = getenv("DEBRID_OLD_APP_DIR"); // tests the move of the old data folder
    if (old) adopt_old_dir(old);
#endif
    mkdir_p(g_app_dir);
}

long long plat_free_space(const char *path) {
    char p[1900];
    snprintf(p, sizeof p, "%s", path);
#ifndef __PROSPERO__
    const char *fake = getenv("DEBRID_TEST_FREE_FILE"); // tests: lines of "<folder> <free bytes>"
    FILE *f = fake ? fopen(fake, "r") : NULL;
    if (f) {
        char dir[1024];
        long long bytes, found = -2;
        while (fscanf(f, "%1023s %lld", dir, &bytes) == 2) {
            size_t n = strlen(dir);
            if (!strncmp(path, dir, n) && (!path[n] || path[n] == '/')) found = bytes;
        }
        fclose(f);
        if (found != -2) return found;
    }
#endif
    struct statvfs vs;
    while (statvfs(p, &vs) != 0) { // not made yet: ask about the folder above
        char *slash = strrchr(p, '/');
        if (!slash || slash == p) return -1;
        *slash = 0;
    }
    return (long long)vs.f_bavail * (long long)vs.f_frsize;
}

// What a drive is made of: the size of its allocation unit (a file takes whole units) and whether it is FAT32, which
// cannot hold a file of 4 GiB or more. FAT32 is "msdosfs" on the console.
void plat_fs_info(const char *path, long long *cluster, int *fat32) {
    char p[1900];
    snprintf(p, sizeof p, "%s", path);
    *cluster = 4096, *fat32 = 0;
#ifndef __PROSPERO__
    const char *fake = getenv("DEBRID_TEST_FS_FILE"); // tests: lines of "<folder> <file system> <cluster bytes>"
    FILE *f = fake ? fopen(fake, "r") : NULL;
    if (f) {
        char dir[1024], kind[32];
        long long bytes, found = -2;
        while (fscanf(f, "%1023s %31s %lld", dir, kind, &bytes) == 3) {
            size_t n = strlen(dir);
            if (!strncmp(path, dir, n) && (!path[n] || path[n] == '/')) {
                found = bytes;
                *fat32 = !strcmp(kind, "msdosfs");
            }
        }
        fclose(f);
        if (found != -2) {
            if (found > 0) *cluster = found;
            return;
        }
    }
#endif
    struct statvfs vs;
    while (statvfs(p, &vs) != 0) { // not made yet: ask about the folder above
        char *slash = strrchr(p, '/');
        if (!slash || slash == p) return;
        *slash = 0;
    }
    // f_frsize is the fundamental block (the allocation unit); on FreeBSD's libc and macOS f_bsize is the preferred I/O size
    if (vs.f_frsize > 0) *cluster = (long long)vs.f_frsize;
    else if (vs.f_bsize > 0) *cluster = (long long)vs.f_bsize;
    struct statfs sf;
    if (statfs(p, &sf) != 0) return;
#if defined(__linux__)
    *fat32 = sf.f_type == 0x4d44; // MSDOS_SUPER_MAGIC (vfat; exFAT is another type)
#else
    *fat32 = !strcmp(sf.f_fstypename, "msdosfs") || !strcmp(sf.f_fstypename, "msdos");
#endif
}

// The size from which a file does not fit a FAT32 drive: 4 GiB. A host test can lower it to try the rule with small files.
long long plat_fat32_limit(void) {
#ifndef __PROSPERO__
    const char *v = getenv("DEBRID_TEST_FAT32_LIMIT");
    if (v && atoll(v) > 0) return atoll(v);
#endif
    return 4ll * 1024 * 1024 * 1024;
}

// What a drive keeps free for the console itself. A host test can set it (even to 0).
long long plat_space_reserve(void) {
#ifndef __PROSPERO__
    const char *v = getenv("DEBRID_SPACE_RESERVE");
    if (v) return atoll(v);
#endif
    return 256ll * 1024 * 1024;
}

#ifdef __PROSPERO__
static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

// The console may omit an expansion slot from readdir or give it the
// same device ID as /mnt. An empty mount directory reports /mnt itself.
static int mounted_slot(const char *root) {
    struct stat st;
    struct statfs fs;
    return !lstat(root, &st) && S_ISDIR(st.st_mode) && !statfs(root, &fs) &&
           !strncmp(fs.f_mntonname, root, sizeof fs.f_mntonname);
}
#endif

int plat_roots(char (*out)[300], int max) {
    int n = 0;
#ifdef __PROSPERO__
    if (max <= 0) return 0;
    snprintf(out[n++], 300, "/data");
    static const char *const slots[] = {"/mnt/ext0", "/mnt/ext1"};
    for (size_t i = 0; i < sizeof slots / sizeof *slots && n < max; i++)
        if (mounted_slot(slots[i])) snprintf(out[n++], 300, "%s", slots[i]);
    DIR *d = opendir("/mnt");
    struct stat mnt;
    if (d && stat("/mnt", &mnt)) closedir(d), d = NULL;
    if (d) {
        struct dirent *e;
        while (n < max && (e = readdir(d))) {
            if (!strcmp(e->d_name, "ext0") || !strcmp(e->d_name, "ext1")) continue;
            char p[300];
            snprintf(p, sizeof p, "/mnt/%s", e->d_name);
            struct stat st;
            if (plat_path_allowed(p) && !stat(p, &st) && S_ISDIR(st.st_mode) && st.st_dev != mnt.st_dev)
                snprintf(out[n++], 300, "%s", p);
        }
        closedir(d);
    }
    qsort(out + 1, (size_t)(n - 1), sizeof *out, by_name);
#else
    const char *roots = getenv("TORBOX_ROOTS"); // colon-separated list for host testing
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", roots ? roots : "/tmp");
    for (char *save, *t = strtok_r(buf, ":", &save); t && n < max; t = strtok_r(NULL, ":", &save))
        snprintf(out[n++], 300, "%s", t);
#endif
    return n;
}

const char *plat_app_dir(void) { return g_app_dir; }
const char *plat_default_folder(void) { return g_default_folder; }

const char *plat_mode(void) {
#ifdef __PROSPERO__
    return "payload";
#else
    return "host";
#endif
}

void plat_log(const char *fmt, ...) {
    char line[1024];
    struct timeval tv;
    gettimeofday(&tv, NULL);
    time_t t = tv.tv_sec;
    struct tm tm;
    localtime_r(&t, &tm);
    int n = snprintf(line, sizeof line, "%02d:%02d:%02d [debrid] ", tm.tm_hour, tm.tm_min, tm.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - n - 2, fmt, ap);
    va_end(ap);
    strcat(line, "\n");
#ifdef __PROSPERO__
    sceKernelDebugOutText(0, line);
#else
    fputs(line, stderr);
#endif
    // Events only (not per chunk): a write to /data can take tens of ms on the console.
    pthread_mutex_lock(&g_log_lock);
    char path[600];
    snprintf(path, sizeof path, "%s/log.txt", g_app_dir);
    struct stat st;
    if (!stat(path, &st) && st.st_size > 512 * 1024) {
        char old[620];
        snprintf(old, sizeof old, "%s.1", path);
        rename(path, old);
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        if (write(fd, line, strlen(line)) < 0) { /* nothing to do */ }
        close(fd);
    }
    pthread_mutex_unlock(&g_log_lock);
}

void plat_notify(const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
#ifdef __PROSPERO__
    notify_request_t req;
    memset(&req, 0, sizeof req);
    strncpy(req.message, msg, sizeof req.message - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
#endif
    plat_log("notify: %s", msg);
}

static int under(const char *path, const char *root) {
    size_t n = strlen(root);
    return !strncmp(path, root, n) && (path[n] == 0 || path[n] == '/');
}

int plat_path_allowed(const char *path) {
    if (!path || path[0] != '/' || strstr(path, "/../") || strstr(path, "/./")) return 0;
    size_t n = strlen(path);
    if ((n >= 3 && !strcmp(path + n - 3, "/..")) || (n >= 2 && !strcmp(path + n - 2, "/."))) return 0;
#ifdef __PROSPERO__
    if (under(path, "/data")) return 1;
    // USB drives: /mnt/usb0.. and extended storage /mnt/ext0..
    if (!strncmp(path, "/mnt/usb", 8) || !strncmp(path, "/mnt/ext", 8)) {
        const char *p = path + 8;
        while (*p >= '0' && *p <= '9') p++;
        return p > path + 8 && (*p == 0 || *p == '/');
    }
    return 0;
#else
    const char *roots = getenv("TORBOX_ROOTS"); // colon-separated list for host testing
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", roots ? roots : "/tmp");
    for (char *save, *r = strtok_r(buf, ":", &save); r; r = strtok_r(NULL, ":", &save))
        if (under(path, r)) return 1;
    return 0;
#endif
}

void plat_local_ip(char *out, size_t len) {
    snprintf(out, len, "127.0.0.1");
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    a.sin_addr.s_addr = inet_addr("8.8.8.8"); // connect() on UDP picks a route; nothing is sent
    if (!connect(s, (struct sockaddr *)&a, sizeof a)) {
        socklen_t l = sizeof a;
        if (!getsockname(s, (struct sockaddr *)&a, &l)) inet_ntop(AF_INET, &a.sin_addr, out, len);
    }
    close(s);
}

void plat_local_ipv4(char *out, size_t len) {
    if (!len) return;
    out[0] = 0;
#ifndef __PROSPERO__
    const char *f = getenv("TORBOX_TEST_NET_DOWN_FILE"); // host tests stand in for "the network is away"
    if (f && !access(f, F_OK)) return;
    if (f && *f) { snprintf(out, len, "127.0.0.1"); return; } // mock traffic needs no non-loopback interface
#endif
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return;
    for (struct ifaddrs *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK))
            continue;
        struct in_addr a = ((struct sockaddr_in *)i->ifa_addr)->sin_addr;
        if (a.s_addr == 0) continue; // 0.0.0.0: waking up, the network has no address yet
        inet_ntop(AF_INET, &a, out, (socklen_t)len);
        break;
    }
    freeifaddrs(list);
}

int plat_net_online(void) {
    char a[INET_ADDRSTRLEN];
    plat_local_ipv4(a, sizeof a);
    return a[0] != 0;
}

int64_t plat_away_ms(void) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static int64_t last, away;
    static int had;
    const int online = plat_net_online();
    pthread_mutex_lock(&lock);
    const int64_t now = plat_now_ms();
    if ((last && now - last > 5000) || (had && !online)) away = now;
    had |= online;
    last = now;
    const int64_t at = away;
    pthread_mutex_unlock(&lock);
    return at;
}

void plat_set_process_name(const char *name) {
#ifdef __PROSPERO__
    if (sceKernelSetProcessName) sceKernelSetProcessName(name); // loaders name every payload "payload.elf"
#else
    (void)name;
#endif
}

int plat_start_thread(void *(*fn)(void *), void *arg) {
    pthread_attr_t attr;
    pthread_t t;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, THREAD_STACK);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&t, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    if (rc) plat_log("pthread_create failed: %d", rc);
    return rc;
}

int64_t plat_now_ms(void) {
    struct timeval tv; // clock_gettime is not exported to titles
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

int64_t plat_now_us(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

void plat_thread_use(plat_use *u) {
    *u = (plat_use){-1, -1, -1};
#ifdef RUSAGE_THREAD
    struct rusage r;
    if (getrusage(RUSAGE_THREAD, &r)) return;
    u->cpu_us = ((int64_t)r.ru_utime.tv_sec + r.ru_stime.tv_sec) * 1000000 + r.ru_utime.tv_usec + r.ru_stime.tv_usec;
    u->pushed = r.ru_nivcsw, u->faults = r.ru_minflt + r.ru_majflt;
#else
    struct timespec t;
    if (!clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) u->cpu_us = (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
#endif
}

void plat_sleep_ms(int ms) { usleep((useconds_t)ms * 1000); }

int plat_is_usb_path(const char *path) {
    if (!path) return 0;
    if (!strncmp(path, "/mnt/usb", 8) && path[8] >= '0' && path[8] <= '9') return 1;
#ifndef __PROSPERO__
    const char *forced = getenv("TORBOX_FORCE_USB_MODE");
    if (forced && !strcmp(forced, "1")) return 1;
#endif
    return 0;
}
