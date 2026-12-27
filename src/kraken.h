#pragma once
#include "app.h"

// Native API, separate from the ShadowMount+ compatibility listener.
enum km_check { KM_ERROR = -1, KM_WAIT, KM_READY, KM_PAUSED };
typedef struct {
    long long id, done, total;
} km_copy;

int km_active(void);
int km_state(sbuf *out);
int km_scan_images(const char *folder);
int km_copy_start(const char *from, const char *home, const char *to, char *error, size_t len);
int km_copy_poll(const char *from, const char *to, km_copy *job, char *error, size_t len);
int km_registered(const char *path, const char *tid, const char *version, char *why, size_t len);
int km_can_remove(const char *path, char *why, size_t len);

// Same bounded, no-proxy transport as the v1 client. No redirects.
int mount_http(const char *url, const char *post, size_t limit, sbuf *out, int *over);
