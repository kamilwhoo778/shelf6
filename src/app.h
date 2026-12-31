// Debrid Manager for PS5: shared declarations.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define APP_NAME "Shelf6 Manager" // shown in the title, the page and the notifications
#define APP_VERSION "2.5.1"
#define DM_PROTOCOL 1 // the version of the loopback API the title and this service agree on
#define APP_TITLE_ID "PPSA98476"
#define APP_REPO "johninnl-mirror/debrid-manager" // the project on github.com whose releases the update check reads
// The same project by its number, which the API addresses it with: the number stays with the project when it is renamed,
// and nobody else can take it, as they could a name that was given up.
#define APP_PROJECT_ID "1515296719"
#define APP_GITHUB "https://github.com"
// The newest releases first. A few, not one, so that a pre-release can be skipped.
#define APP_RELEASES_API "https://api.github.com/repositories/" APP_PROJECT_ID "/releases?per_page=5"
#define APP_PORT 8094
#define APP_PORT_TRIES 5 // a busy port: the next one is taken, up to this many (the title looks in the same range)
#define APP_LEGACY_PORT 8080 // versions before 1.1.1 listened here: a new server stops such an old one first
#define THREAD_STACK (1024 * 1024) // below 2 MiB: titles take bigger stacks from the small flexible pool

// ---- platform (platform.c) ----
void plat_init(void);
void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void plat_notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *plat_app_dir(void);        // where the key, the queue and the log live
const char *plat_default_folder(void); // default download folder
const char *plat_mode(void);           // "payload", "title" or "host"
int plat_path_allowed(const char *path); // may the title browse and the service write this path?
void plat_local_ip(char *out, size_t len);
int plat_start_thread(void *(*fn)(void *), void *arg); // detached, THREAD_STACK
int64_t plat_now_ms(void);
int64_t plat_now_us(void);
// What the calling thread has used so far: time on a processor, how often it was pushed off one, and page faults (-1 = not known).
typedef struct {
    int64_t cpu_us, pushed, faults;
} plat_use;
void plat_thread_use(plat_use *u);
void plat_sleep_ms(int ms);
int plat_is_usb_path(const char *path);
// The console's IPv4 address, "" when it has none: it goes away on the way into rest mode and comes back on
// waking, which is how the server notices a rest mode (the process itself keeps running).
void plat_local_ipv4(char *out, size_t len);
int plat_net_online(void); // 0 while the console has no network address
// When the console was last away: in rest mode (nothing asked this for 5 seconds), or without the network it had before.
// 0 = never. What counts quiet time asks it every second or so, and counts from there.
int64_t plat_away_ms(void);
void plat_set_process_name(const char *name); // so process lists show the app's name, not "payload.elf"

// ---- small string buffer (util.c) ----
typedef struct {
    char *data;
    size_t len, cap;
} sbuf;
void sb_init(sbuf *b);
void sb_free(sbuf *b);
int sb_add(sbuf *b, const void *data, size_t len);
int sb_puts(sbuf *b, const char *s);
int sb_printf(sbuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void sb_json_str(sbuf *b, const char *s); // appends a quoted, escaped JSON string
int mkdir_p(const char *path);
void fmt_size(long long b, char *out, size_t len); // "1.2 GB", "300 MB"
void sanitize_name(char *s);              // a safe file name component (also for exFAT)
int sanitize_relpath(const char *in, char *out, size_t len); // "a/b/c" made of sanitized components
int url_decode(char *s);
const char *form_get(const char *form, const char *key, char *out, size_t len); // x-www-form-urlencoded
void url_encode(const char *in, char *out, size_t len);
void safe_device_url(const char *url, const char *hosts, const char *fallback, const char *device_code, char *out,
                     size_t len); // a sign-in's address for the QR code: the service's own page, never one with the code
int sha256_file(const char *path, char hex[65], long long *size); // sha256.c
int sha256_buf(const void *data, size_t len, char hex[65]); // sha256 of memory

// ---- minimal JSON reading (json.c) ----
// Finds key in the object that starts at obj (top level of it only); returns a pointer to the value or NULL.
const char *json_find(const char *obj, const char *key);
int json_string(const char *val, char *out, size_t len); // 0 on success
int json_bool(const char *val);                          // 1 true, 0 false, -1 not a bool
long long json_int(const char *val, long long def);
long long json_num(const char *val, long long def); // the same, for a number that may come as a string
const char *json_array_first(const char *arr); // first element of the array at arr, or NULL
const char *json_array_next(const char *elem); // element after elem, or NULL
const char *json_end(const char *val);         // just past the value at val, or NULL

// ---- providers, stored keys and HTTPS (net.c) ----
enum { PROV_TORBOX, PROV_RD, PROV_PM, PROV_AD, PROV_COUNT };
typedef struct {
    const char *id, *title, *key_file;
} provider;
extern const provider providers[PROV_COUNT];
int prov_find(const char *id); // -1 if unknown
const char *cred_path(int prov);
int cred_get(int prov, char *out, size_t len); // 0 = stored key copied out
int cred_set(int prov, const char *key);
void cred_clear(int prov);
typedef struct {
    int before, after, err;
} net_sock_info;
void net_apply(void *curl_handle); // CA bundle, socket tuning and common options for every curl handle
void net_apply_dl(void *curl_handle, net_sock_info *si); // download-tuned options (HTTP/1.1, identity, keepalive, SO_RCVBUF)
int net_doh_perform(void *curl_handle, const char *url); // perform easy request with DoH for public names, retry with system DNS
int net_doh_setup(void *curl_handle, const char *url); // apply DoH option for multi/curl_multi requests; 1 if applied
int net_doh_failed(void *curl_handle, int curl_code); // no address from DoH for this request? Then DoH rests a while; 1 if it was in use
int net_is_debrid_cdn(const char *url);
int net_is_torbox_cdn(const char *url); // the servers each service gives files from
int net_is_rd_cdn(const char *url);
int net_is_pm_cdn(const char *url);
int net_is_ad_cdn(const char *url);
// Never more connections to these services, for downloads (dl.c) and streams (stream.c) alike.
#define CONNS_PM 8 // measured on the console without one refused request
#ifndef CONNS_AD
#define CONNS_AD 8 // measured too (16 as well, and not faster); a measuring build gives another number
#endif
void net_host_of(const char *url, char *out, size_t len);
// method "GET" or "POST" (form = x-www-form-urlencoded body); bearer may be NULL; total gets X-Total-Count (or -1).
// Returns the HTTP status, 0 on a transport error (err set).
int net_request(const char *method, const char *url, const char *bearer, const char *form, sbuf *body,
                long long *total, char *err, size_t errlen);
// The same without the count, for an answer that is of no use after timeout_ms.
int net_request_within(const char *method, const char *url, const char *bearer, const char *form, long timeout_ms, sbuf *body,
                       char *err, size_t errlen);
int net_get_within(const char *url, long timeout_ms, sbuf *body); // a GET without an account; the HTTP status, 0 = no answer
// POST with a JSON body and no account: returns the HTTP status (0 = no answer, err set).
int net_json(const char *url, const char *json, sbuf *body, char *err, size_t errlen);
// method "GET" or "POST" with a JSON body, optional bearer, caller-chosen timeout (ms). Status, 0 on transport error.
int net_request_json(const char *method, const char *url, const char *bearer, const char *json, long timeout_ms, sbuf *body,
                     char *err, size_t errlen);
// POST an x-www-form-urlencoded body with optional bearer and timeout (ms). Status, 0 on transport error.
int net_form_within(const char *url, const char *bearer, const char *form, long timeout_ms, sbuf *body, char *err,
                    size_t errlen);
// POST multipart/form-data (pairs of name, value), optional bearer and timeout (ms). Status, 0 on transport error.
int net_multipart(const char *url, const char *bearer, const char *fields[][2], int n, long timeout_ms, sbuf *body, char *err,
                  size_t errlen);

// ---- the accounts (accounts.c) ----
// The service rejected this key itself (not: it did not answer, or the account may not do this). Counts while key is the stored one.
void accounts_refused(int prov, const char *key);
void accounts_forget(int prov); // the key changed or is gone: forget the user and the refusal, and drop an answer that is on its way
void accounts_look(void);       // asks each service whose account is not known yet, or which refused the key: a thread for each
void accounts_json(int prov, sbuf *out); // "logged_in":bool,"user":{...}|null,"refused":bool,"user_error":"..."

// ---- TorBox (torbox.c) ----
void tb_init(void);
int tb_web_add(const char *link, sbuf *result, char *err, size_t errlen);
int tb_web_cached(const char *link);
void tb_web_status(long long id, sbuf *result);
int tb_get(const char *path_and_query, const char *key, sbuf *body, char *err, size_t errlen);
int tb_get_public(const char *path_and_query, long timeout_ms, sbuf *body); // without an account; the HTTP status, 0 = no answer
// Validates key with user/me: 1 valid (user gets {"name","plan","expires"}), 0 the key was rejected, -1 any other answer or none.
int tb_check_key(const char *key, sbuf *user, char *err, size_t errlen);
// Requests a download link. kind: "torrents", "webdl", "usenet". file_id < 0 = zip of the item.
int tb_request_link(const char *kind, long long item_id, long long file_id, char *url, size_t urllen, char *err,
                    size_t errlen);

// ---- TorBox's servers (tbservers.c) ----
int tbs_passed_over(const char *url); // did this link's server fail in the last five minutes?
// The link on the nearest other server that has not failed lately: 1 when there is one. failed: the link's own server did.
int tbs_elsewhere(const char *url, int failed, char *out, size_t len);

// ---- Real-Debrid (realdebrid.c) ----
void rd_init(void);
// Validates key with /user: 1 valid (user gets {"name","type","expires","premium_seconds"}), 0 refused, -1 error.
int rd_check_key(const char *key, sbuf *user, char *err, size_t errlen);
// what: "torrents" or "downloads". out gets {"ok":true,"page","total","data":[...]}. Returns the HTTP status.
int rd_list(const char *what, int page, int limit, sbuf *out, char *err, size_t errlen);
// out gets the torrent with selected files paired to their links. Returns the HTTP status.
int rd_info(const char *id, sbuf *out, char *err, size_t errlen);
// Hoster link -> direct download URL (+ file name, max chunks). *permanent: retrying will not help.
// Adds a magnet and selects all files (search). id gets the torrent id; select_err gets a selectFiles failure. 0 ok.
int rd_search_add(const char *magnet, char *id, size_t idlen, char *select_err, size_t sellen, char *err, size_t errlen);
int rd_unrestrict(const char *link, char *url, size_t urllen, char *name, size_t namelen, int *chunks, long long *filesize, int *permanent,
                  char *err, size_t errlen);

// ---- Premiumize (premiumize.c) ----
void pm_init(void);
int pm_available(void); // 0 when this build has no Premiumize OAuth client ID
// Validates the token with /api/account/info: 1 valid (user gets {"name","premium","premium_until","limit_used"}),
// 0 refused, -1 error.
int pm_check_key(const char *key, sbuf *user, char *err, size_t errlen);
// what: "folder" (the folder id, "" = the cloud's root) or "transfers". out gets {"ok":true,...}.
// Returns the HTTP status (200 on success).
int pm_list(const char *what, const char *id, sbuf *out, char *err, size_t errlen);
// A file in the cloud (by id) -> a fresh download link (+ file name).
int pm_file_link(const char *id, char *url, size_t urllen, char *name, size_t namelen, int *permanent, char *err,
                 size_t errlen);
// A hoster link -> what Premiumize would download for it: out gets {"ok":true,"content":[{"path","size"}]}.
int pm_directdl(const char *link, int gfs, sbuf *out, char *err, size_t errlen);
int pm_energy_link(const char *url);
// The direct download link for entry idx (0-based) of that answer (+ file name).
// Adds a magnet to the user's cloud (search): starts a transfer, id gets the transfer's id. 0 ok.
int pm_search_add(const char *magnet, char *id, size_t idlen, char *err, size_t errlen);
int pm_unlock(const char *link, long long idx, char *url, size_t urllen, char *name, size_t namelen, int *permanent,
              char *err, size_t errlen);

// ---- AllDebrid (alldebrid.c) ----
void ad_init(void);
// Validates key with /v4/user: 1 valid (user gets {"name","premium","trial","premium_until"}), 0 the key was rejected, -1 any other
// answer or none.
int ad_check_key(const char *key, sbuf *user, char *err, size_t errlen);
// what: "magnets" (the torrents: {"id","filename","bytes","added","status","progress"} and, when AllDebrid gave them, "files":
// [{"id","path","bytes","link"}]) or "links" (the saved links: {"id","filename","bytes","added","link","host"}), newest first. out gets
// {"ok":true,"page","total","data":[...]}. Page 1 asks AllDebrid, the others come from the list page 1 got. Returns the HTTP status.
int ad_list(const char *what, int page, int limit, sbuf *out, char *err, size_t errlen);
int ad_info(const char *id, sbuf *out, char *err, size_t errlen); // current status and files of one added torrent
int ad_files(const char *id, sbuf *out, char *err, size_t errlen); // one torrent: {"ok":true,"id","files":[...]}. Returns the HTTP status.
// A link of AllDebrid's lists -> a direct link (+ file name). A link it still has to prepare is asked for every 5 s, for wait_s at
// most, while keep_on(ud) says so (NULL: until the service stops). keep_on is called only then, first at once and then every 100 ms.
// 0 ok, -1 with err ("" when keep_on ended it); *permanent: trying again will not help.
int ad_unlock(const char *link, int wait_s, int (*keep_on)(void *), void *ud, char *url, size_t urllen, char *name, size_t namelen,
              long long *filesize, int *permanent, char *err, size_t errlen);
#define AD_PREPARING "AllDebrid is preparing this file" // what is said meanwhile
#define AD_PATIENT_S 120 // how long a download or an install in the queue waits for that
#define AD_PRESSED_S 12  // ... and someone who just pressed a button: the app gives up after 20
// Adds a magnet to the account (search): id gets the torrent's id. 0 ok, else the HTTP status to answer with (401: the sign-in, 502:
// anything else) with err.
int ad_search_add(const char *magnet, char *id, size_t idlen, char *err, size_t errlen);
void ad_forget(void); // the account changed or is gone: the lists and files kept in memory go, also one that is on its way

// ---- signing in with a device code (signin.c; each service's part is in its own file) ----
// This is the only way an account is added: no API key is typed or pasted. The console asks the service for a
// code, the page shows it (as text and as a QR code), the user approves it on the service's site and the console
// polls until the service hands out the key or token.
// Phases of a sign-in: nothing running, asking the service for a code, waiting for the user to approve it on the
// service's site, stopped with an error.
enum { SIGN_IDLE, SIGN_STARTING, SIGN_WAITING, SIGN_FAILED };
// What one poll of a sign-in got.
enum { POLL_OK, POLL_PENDING, POLL_SLOW_DOWN, POLL_DENIED, POLL_EXPIRED, POLL_NETWORK, POLL_ERROR };
typedef struct {
    char device_code[512]; // secret: polled with, never shown, logged or sent to the browser
    char user_code[64];     // the code to type or scan: shown, never logged
    char verify[400];       // the service's page: the QR code's address and the page's link
    char client_id[128], client_secret[256], access[256], refresh[256]; // Real-Debrid's sign-in
    long long expires_in;   // seconds; 0 = not said
    int interval;           // seconds between polls
} sign_code;
// Each service: start asks for a code (0 ok, -1 refused or unreachable: err says which, in plain words); poll is
// one request that answers with a POLL_ value (the key or tokens go into c or key).
int tb_signin_start(sign_code *c, char *err, size_t errlen);
int tb_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen);
int rd_signin_start(sign_code *c, char *err, size_t errlen);
int rd_signin_poll(sign_code *c, char *err, size_t errlen); // POLL_OK: c->access and c->refresh are set
int rd_signin_save(const sign_code *c); // stores the token and what refreshes it: 0 ok
void rd_signout(void); // forgets what refreshed the token (logging out)
int pm_signin_start(sign_code *c, char *err, size_t errlen);
int pm_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen);
int ad_signin_start(sign_code *c, char *err, size_t errlen); // user_code: the PIN; device_code: the secret that goes with it
int ad_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen);

int signin_available(int p); // Premiumize needs this build's OAuth client ID
// Starts a sign-in for provider p (one at a time per provider): 0 started, -1 one runs already, -2 it cannot here.
int signin_start(int p);
void signin_cancel(int p); // stops a running sign-in; a late approval is not stored
// out gets {"ok":true,"provider","phase","user_code","verification_url","message","available","logged_in","finished"}:
// logged_in: a key is stored; finished: this sign-in stored it.
// The device code itself never leaves the console.
void signin_json(int p, sbuf *out);

// ---- update check (update.c) ----
void update_init(void);
// out gets {"ok":true,"current","latest","newer","url","name","published","checked"}; fresh skips the cache.
void update_json(sbuf *out, int fresh);
int update_version_cmp(const char *a, const char *b); // "v1.2.3" style versions: <0, 0, >0
int sha256_text(const char *text, char hex[65]);      // a .sha256 file's first word ("sha256:<hex>" or bare hex), to lower-case hex: 0 ok
int sha256_for(const char *sums, const char *name, char hex[65]); // the line "<hex>  <name>" of a SHA256SUMS file: 0 ok, -1 none
// What the latest release offers as the title package (PPSA98476.zip), from the same answer as the update check.
typedef struct {
    char tag[64];       // the release's tag ("" when nothing is known)
    char error[200];    // why the last check failed, "" if it worked
    int checked;        // a check has been made
    int has_zip;        // the release has PPSA98476.zip
    char zip_url[512];
    long long zip_size; // bytes, as the release says, 0 = not said
    char sha_url[512];  // the PPSA98476.zip.sha256 asset, "" if none: where the package's SHA-256 comes from
    char sums_url[512]; // the SHA256SUMS asset, "" if none: the package's SHA-256 when there is no .sha256 asset
} title_release;
// fresh 1 asks GitHub again, 0 uses the 6-hour cache, -1 never touches the network.
void update_title_release(title_release *out, int fresh);

// ---- title updates (titleupdate.c): the daemon installs a new PPSA98476 while the title is closed ----
void titleupdate_init(void); // at start-up: removes leftovers, and puts the previous title back after an interrupted swap
// out gets the installed and latest title versions, whether an update can be installed, and the running job's phase.
// fresh 1 asks GitHub again, 0 uses the cache, -1 never touches the network.
void titleupdate_json(sbuf *out, int fresh);
// Starts the update in the background: 0 started, -1 not possible (err says why, in plain words).
int titleupdate_start(char *err, size_t errlen);

// ---- async disk writer (writer.c) ----
#define WBLOCK_SIZE (128 * 1024)
#define WPOOL_MAX 128
#define WPOOL_COMPACT 64

typedef struct wblock {
    char *data;
} wblock;

typedef struct writer writer;
typedef void (*writer_commit_fn)(void *ctx, int seg_idx, int64_t new_pos);
typedef void (*writer_state_fn)(void *ctx);

writer *writer_start(int fd, int pool_blocks, void *wakeup_multi, writer_commit_fn on_commit, writer_state_fn on_state,
                     void *cb_ctx);
wblock *writer_take(writer *w);
void writer_release(writer *w, wblock *b);
void writer_enqueue(writer *w, wblock *b, int seg_idx, int64_t offset, size_t len);
int writer_has_free(writer *w);
int writer_disk_error(writer *w);
void writer_stats(writer *w, int64_t *written, size_t *buffered, unsigned *write_max_ms, uint64_t *write_calls);
int writer_finish(writer *w, int do_fsync);

// ---- disk space (platform.c) ----
long long plat_free_space(const char *path); // free bytes where path is, or would be; -1 = cannot tell
// The drive's allocation unit (4096 when unknown) and whether it is FAT32 (a file of 4 GiB or more cannot go there).
void plat_fs_info(const char *path, long long *cluster, int *fat32);
long long plat_space_reserve(void); // bytes a drive keeps free for the console
long long plat_fat32_limit(void);   // a file of this size or more does not fit a FAT32 drive (4 GiB)
// The drives the service may write to: "/data" first, then the USB and extended ones that are there. Returns how many.
int plat_roots(char (*out)[300], int max);

// ---- unpacking archives (extract.c) ----
// A zip or rar, or one part of a split rar? key then says which set it belongs to (same folder and key).
int arc_kind(const char *name, char *key, size_t len);
typedef struct {
    void (*progress)(void *ctx, long long done, long long total); // bytes of the archive read
    int (*stop)(void *ctx);                                       // 1 = give up
    void *ctx;
    // optional: the room unpacking a set takes (bytes), and the biggest file in it (largest), when the archive says it
    void (*need)(void *ctx, long long bytes, long long largest);
    // optional: what the other downloads on this drive still have to write: unpacking must leave that room to them
    long long (*others)(void *ctx);
} arc_cb;
// PASSWORD: one is needed, or is wrong. MISSING: not all parts of the set are there (yet).
enum { ARC_OK, ARC_FAILED, ARC_NOSPACE, ARC_STOPPED, ARC_PASSWORD, ARC_MISSING };
// Unpacks the set key found in dir into dir, with the archives inside it. ARC_OK with a message in err means it
// was unpacked but something inside could not be: the downloaded archive is then kept.
int arc_unpack(const char *dir, const char *key, const char *password, int delete_after, const arc_cb *cb,
               char *err, size_t errlen);

// ---- downloads (dl.c) ----
void dl_init(int workers);
// kind: "torrents", "webdl", "usenet", "url", "rd" (a Real-Debrid hoster link), "ad" (a link of AllDebrid's), "pm" (a hoster link Premiumize
// downloads directly: file_id = which entry of its answer, -1 = the first) or "pmfile" (a file in the Premiumize
// cloud: url = its id). Returns the job id or -1 (err set).
int dl_add(const char *kind, long long item_id, long long file_id, const char *url, const char *folder,
           const char *subdir, const char *name, long long size, long long *need, long long *left, char *err,
           size_t errlen); // size > 0: refused (-2, need and left set) when it cannot fit in folder
int dl_add_image(const char *kind, long long item_id, long long file_id, const char *url, const char *folder,
                 const char *name, long long size, long long *need, long long *left, char *err, size_t errlen);
// A waiting, paused or failed job goes to another folder, with what it has downloaded. -2 = it will not fit.
int dl_move(int id, const char *folder, char *err, size_t errlen);
int dl_password(int id, const char *password); // for a job whose archive needs one: unpacks again
void dl_settings_json(sbuf *out);
// The room on folder's drive for downloads about to be queued (see dl.c); drives: also say what each other drive has
void dl_space_json(sbuf *out, const char *folder, long long need, long long archive, long long files, long long largest,
                   int drives);
void dl_default_folder(char *out, size_t len);
void dl_jobs_json(sbuf *out);
int dl_cancel(int id);
int dl_pause(int id);
// -1 (or NULL) leaves a setting as it is.
void dl_settings(const char *folder, int unpack, int delete_after, int parallel, int connections, int auto_remove, int date_order);
void dl_maintenance(void); // safe, successful completion cleanup on the server tick (independent of the UI)
// Installing finished downloads (smp.c): -1 or NULL leaves a setting as it is. The destination is the homebrew folder of
// the drive chosen for game folders and images (default /data/homebrew).
void dl_install_settings(int auto_install, int delete_after_install, const char *destination);
void dl_install_settings_get(int *auto_install, int *delete_after_install, char *destination, size_t len);
// One row per job, for finding what can be installed. root: where its files are (its sub-folder, or its own file when
// it has none); ready: the job finished completely, so its files can be used. busy says why not, in plain words.
// unpacked: an archive whose unpacking ended completely in this run, so what it held is on disk; an archive that was not
// unpacked (unpacking off, or a part still missing) holds content nobody has seen.
typedef struct {
    int id, ready, root_is_file, is_archive, unpacked;
    int active; // queued, downloading, unpacking or moving, or a worker still holds it: nothing of it may be deleted
    int resumable; // paused or failed: it may be resumed, and its half-written .part files (if any) are in its folder
    char folder[1024], root[1800], path[1800], busy[64];
    char name[256]; // what the download is called on the Downloads screen
} dl_output;
dl_output *dl_outputs(int *count); // free() it
unsigned dl_outputs_signature(void); // changes when dl_outputs() would answer something else
int dl_retry(int id);
int dl_remove(int id);
int dl_order(int id, const char *to); // a queued job's turn: "up", "down" or "top" among the queued jobs
void dl_clear_finished(void);
void dl_shutdown(void);
int dl_active_count(void);

// ---- web server (httpd.c / api.c) ----
typedef struct {
    int fd;
    char method[8];
    char path[1024];
    char query[4096];
    char *body;
    size_t body_len;
    int has_app_header; // X-Debrid-Manager present (refuses cross-site form posts)
    char range[128];    // the Range header's value, "" if none
} http_req;
int httpd_listen(int port); // binds and listens on 127.0.0.1 (a host build: all addresses with DEBRID_LISTEN_ANY=1; the console build never): the socket, or -1 if the port is taken
int httpd_port(void);       // the port served on
// The title (the full-screen front end) sends "X-Debrid-Manager-Title: <version>" with every request; the time of the
// latest one is kept so the service knows whether the title is open.
#define TITLE_PRESENT_MS 5000 // the title is open this long after its latest request began or ended
void title_seen_note(void);       // a request carrying the title header arrived (any thread)
void title_request_begin(void);   // ... and is being handled
void title_request_end(void);     // ... and has been answered
int64_t title_seen_ms_ago(void);  // milliseconds since the latest began or ended, -1 if none ever arrived
int title_running(void);          // 1 while one is being handled, and for 5 seconds after the latest began or ended
void api_init(void);              // records the start time that /api/health reports as uptime
int httpd_run(int listen_fd); // serves until httpd_stop() is called or the process is asked to stop (SIGTERM)
void httpd_stop(void);
void httpd_init_signals(void); // from start-up: SIGTERM/SIGINT stop, SIGCONT marks a resume
int httpd_stopped(void); // 1 once a stop was asked for
// Rest mode closes the listening socket without telling the process: the server notices the console waking up
// (a SIGCONT, or its network address going away and coming back), closes that socket and opens a new one. This
// counts the times it did, so downloads can start their retries over after each one.
unsigned httpd_wakes(void);

void http_send(int fd, int status, const char *ctype, const void *body, size_t len, const char *extra_headers);
void http_send_json(int fd, int status, const sbuf *body);
int http_send_raw(int fd, const void *data, size_t len); // 0 = all sent
void api_handle(http_req *req);

// ---- streaming to the PS5 package installer (stream.c) ----
// Where a package comes from: a link as /api/install takes it (kind rd, pm, pmgfs (index:link), pmfile, ad, url or a TorBox kind), or, with local,
// a file on this console (link is its path).
typedef struct {
    char kind[12], *link, name[256];
    int local;
    int patient; // a link AllDebrid has to prepare first: 1 waits AD_PATIENT_S for it, 0 AD_PRESSED_S
    int (*keep_on)(void *); // ... while this says so (see ad_unlock); may be NULL
    void *ud;
} inst_source;
// Makes a link servable at /stream/<token>/<name> (kind rd, pm, pmgfs (index:link), pmfile, ad, url, or a TorBox kind with link "item:file");
// name may be NULL (the provider's or the link's name). out gets the stream as JSON, token_out (33) its token.
int stream_create(const char *kind, const char *link, const char *name, sbuf *out, char *token_out, char *err,
                  size_t errlen);
// The stream of an install in the queue (instqueue.c), under the token the queue gave it; url gets the address the console
// pulls it from. One that exists is used again. The package may be a file on this console.
// STREAM_NO_PLACE: every place is taken by a stream that is being read. Try again a little later.
#define STREAM_NO_PLACE -2
int stream_open(const char *token, const inst_source *src, char *url, size_t urllen, char *err, size_t errlen);
void stream_adopt(const char *token); // after a restart: this stream belongs to an install in the queue
void stream_end(const char *token, int ins, const char *err); // its install is over: ins says how (instqueue.c)
void stream_unowned(void); // after a restart, once the queue has adopted its streams: what the others say of their install
void stream_token(char out[33]);
void stream_name(const char *kind, const char *link, const char *hint, char *out, size_t len); // the name a stream would get
enum { STREAM_GOES_ON = 0, STREAM_DELIVERED, STREAM_STALLED, STREAM_HUNG_UP };
typedef struct {
    char token[33], kind[12], name[256], content_id[48], status[24], error[300];
    long long size, served, ins_done, ins_total, ahead;
    long long idle_s, ins_age_s, report_age_s, ins_time_s;
    int requests, active, ins, speed_ok;
    double speed, net_speed;
    int conns, conns_busy; // connections it may use and those at work, 0 while nothing is read ahead
    const char *pace;      // what it waited for in the last 20 s: "ps5" or "download" ("" = not measured)
    int outcome; // STREAM_*: what the console's reading of an installing package says
} stream_view;
int stream_get(const char *token, stream_view *v); // 0, or -1 when there is no such stream
void stream_view_json(const stream_view *v, sbuf *out); // an entry of /api/streams, without its last brace
// A finished/failed install or idle stream, by token or its first 8 characters; force also stops a running one.
int stream_remove(const char *id, int force);
// The direct link, the size and (when it says one) the name behind a link, for reading a part of the file. Makes no stream.
int stream_resolve(const inst_source *src, char *direct, size_t dlen, char *name, size_t nlen, int64_t *size,
                   char *err, size_t errlen);
void stream_handle(http_req *req); // GET/HEAD /stream/<token>/...
void stream_list_json(sbuf *out, int first); // the streams that belong to no install in the queue, as entries of an array
void stream_init(void); // restores streams saved before a restart

// ---- the installer helper (installer.c) ----
// A small program of its own (installer/, pkg-installer.elf in the app's assets) that makes the console's install call and
// says how an install goes. The service sends it to the payload loader when the first install needs it; it attaches to this
// server with a one-time key and stays. The events come from the thread that reads its connection, never under a lock of
// installer.c.
typedef struct {
    char word[16]; // the console's own: "downloading", "playable", ..., "none", or "unreadable" with the code in error
    long long downloaded, total;
    int copy_only, copy_percent;
    unsigned error;
} inst_status;
typedef struct {
    void (*accepted)(const char *id, const char *content_id, int type); // type 0 a full game, 1 DLC, 2 an update
    void (*refused)(const char *id, unsigned code);
    void (*status)(const char *id, const inst_status *st); // once a second for the install it follows
    void (*cancelled)(const char *id, unsigned code);
    void (*lost)(int hung); // the helper is gone; hung: its install call did not return in time
} inst_events;
void inst_init(const inst_events *ev);
enum { INST_READY = 0, INST_NO_HELPER, INST_NO_LOADER, INST_NO_ANSWER };
int inst_ready(char *why, size_t len); // starts the helper when none is attached (waits for it); why gets the sentence
// Messages to the attached helper: 0 sent, -1 there is none.
int inst_install(const char *id, const char *url, const char *name);
int inst_follow(const char *id, const char *content_id, int type);
int inst_cancel(const char *id, const char *content_id);
int inst_done(const char *id); // stop following it
void inst_attach(http_req *r); // POST /api/installer/attach: keeps the connection until the helper goes

// ---- the install queue (instqueue.c) ----
// Packages on their way into the console's own installer, one at a time, with their result.
void iq_init(void); // after stream_init: goes on with what a restart interrupted
// Adds a package: returns the HTTP status, out gets the answer (a refusal has a code, and questions the player may say yes to;
// accept lists the codes that were, separated by commas). token gets its token, "" when it was not added.
int iq_add(const inst_source *src, const char *accept, char token[33], sbuf *out);
int iq_base_waiting(const char *title_id); // is the full game of this title in the list and still to come?
int iq_answer(const char *id, int go); // to the questions of one that asks at its turn: install it, or take it off the list
void iq_clear_installed(int local); // takes what is installed off the list: the stream installs, or those of downloaded packages that the Install screen has read
int iq_remove(const char *id, int force); // takes it off the list; force also stops one that runs. Other streams too
// How an install goes: ins is 1 starting, 2 installing, 3 installed (the console's records show it), 4 failed, 5 stopped, 6 waiting,
// 7 needs an answer, 8 finishing, 9 done but not confirmed, 10 held (its game did not install). -1 when it is not on the list.
int iq_state(const char *token, int *ins, long long *done, long long *total, char *err, size_t errlen);
const char *iq_state_name(int state);
void iq_list_json(sbuf *out); // GET /api/streams: the queue, then the other streams

// ---- installing finished downloads through ShadowMountPlus (smp.c) ----
// Finds PKGs, game folders and images in the output of finished jobs and installs them: through ShadowMountPlus's JSON
// API on loopback port 10101 (its package queue for PKGs, its sources/install for folders and images), or through
// the console's own installer (instqueue.c) for a PKG when ShadowMountPlus is not there. Everything runs on one worker; the routes answer from its state.
// Direct image installs write to the selected volume once. SMP registers the completed file in place.
int smp_image_name(const char *name);
int smp_image_directory(const char *folder);
int smp_prepare_image(const char *folder, char *err, size_t errlen);
int smp_register_image(const char *path); // 0 failed, 1 SMP accepted, 2 verify Kraken in the background
void dl_check_images(void);
void smp_init(void); // after dl_init: starts the worker
void smp_installs_json(sbuf *out);      // GET /api/installs
void smp_destinations_json(sbuf *out, int fresh);  // GET /api/installs/destinations
// POST /api/installs/add: returns the HTTP status, out gets the answer. dest "" = the saved choice; confirm: install
// even if this version or a newer one is installed; base_first: for a patch or DLC, install its base game first.
int smp_add(const char *path, const char *dest, int confirm, int base_first, sbuf *out);
int smp_cancel(const char *path, sbuf *out); // POST /api/installs/cancel ("" = everything)
void smp_rescan(void);                        // POST /api/installs/rescan
int smp_dismiss(const char *path, sbuf *out);  // POST /api/installs/dismiss: off the Install screen; the files are never touched
// POST /api/installs/delete: the downloaded files of one Install item (path) or of one finished download (job id > 0), in two
// steps. preview: answers what a deletion would take (paths, files, bytes, downloads) with a token (HTTP 200). Without preview,
// token (from that answer) asks for the deletion: nothing is busy with the files, it is marked and queued (HTTP 202), and the
// deletion measures the files again just before it removes them, and removes them through the one safe remover only when they
// are what the token says (otherwise it fails with "changed"); the result is in smp_installs_json ("deletes"). Out gets the
// answer or the plain reason nothing will be deleted; returns the HTTP status.
int smp_delete_files(const char *path, int job_id, int preview, const char *token, sbuf *out);
int smp_job_deleting(int job_id);              // 1 while a deletion the user asked for is going to take this download's files
int smp_path_deleting(const char *path);          // 1 while a deletion the user asked for is going to take files at or around this path
void smp_output_renewed(const char *path);        // a download finished successfully at this path: notes at or inside it that files are only partly left are dropped
int smp_scan(void);                           // asks ShadowMountPlus to scan again (after a title update): 1 when it answered
int smp_game_path(const char *title_id, char *path, size_t len); // where it lists a title from: 1 when it answered, path "" if not listed
void smp_icon(http_req *r);                   // GET /api/installs/icon?path=
void smp_art(http_req *r);                    // GET /api/installs/art?path=&kind=pic0|pic1
#ifndef __PROSPERO__
int smp_selftest_call(const char *endpoint, int get);
int smp_selftest_remove(const char *folder, const char *root, const char *path, char *why, size_t wlen);
int smp_selftest_runnable(const char *folder, const char *root, const char *path, char *why, size_t wlen);
int smp_selftest_copy_runnable(const char *home, const char *name, char *why, size_t wlen);
#endif

// ---- what is installed on the console, read from its own records, read-only (installed.c) ----
enum { PKG_UNKNOWN = 0, PKG_BASE, PKG_PATCH, PKG_DLC };
typedef struct {
    char content_id[40], title_id[16], title_name[200], category[16], app_ver[24];
    int kind; // PKG_*
    long long full_size; // the whole package, as its header has it (also when the rest could not be read), 0 = it does not say
    int outer;           // its header is in an outer container, as in packages for the PS5: those end in a zip (pkgend.c)
} pkg_meta;
int pkg_read_meta(const char *path, pkg_meta *m); // a .pkg's header and param.sfo; 0 when it could be read
// The same from anywhere: fn reads len bytes at off (0 = all of them). PKG_NOT_A_PACKAGE: it was read, and is something else.
typedef int (*pkg_read_fn)(void *ud, uint64_t off, void *dst, size_t len);
enum { PKG_READ_OK = 0, PKG_READ_FAILED = -1, PKG_NOT_A_PACKAGE = -2 };
int pkg_read_meta_from(pkg_read_fn fn, void *ud, uint64_t size, pkg_meta *m);
int pkg_read_fd(void *ud, uint64_t off, void *dst, size_t len); // a pkg_read_fn for a file: ud points to its descriptor

// ---- the zip at the end of a package for the PS5 (pkgend.c) ----
#define PKG_END_CUT "The end of this package is missing, so the PS5 will probably refuse it."
enum { PKG_END_FAILED = -1, PKG_END_NONE = 0, PKG_END_ZIP, PKG_END_SUMS }; // not read; no zip there; a zip; one with the table of checksums
int pkg_read_end(pkg_read_fn fn, void *ud, uint64_t size, uint64_t *at, uint64_t *len); // PKG_END_*; at and len say where the table is
int pkg_end_missing(const char *path); // 1 for a package on this console that should end in that zip and does not
enum { INST_NO = 0, INST_YES = 1, INST_UNKNOWN = 2 };
// Is this content installed, as the console's records say? kind "base", "patch" or "dlc"; content_id is needed for DLC
// and, when given, ties base and patch to that edition. version gets the installed version when it can be read, and
// source says what answered (for the log and the report). INST_UNKNOWN when the records cannot say: never "no".
int installed_state(const char *title_id, const char *kind, const char *content_id, char *version, size_t vlen, char *source, size_t slen);
// The same with the evidence a delete needs: the installed package's size (a base's app.pkg, a patch's patch.pkg, or the
// matching .pkg inside a DLC's folder; 0 when there is none), whether app.db answered for a base (1 a row, 0 no row,
// -1 unreadable, -2 not asked) and, for a DLC, whether a package with exactly this content id is in its folder.
typedef struct {
    char version[40], source[120];
    long long size;
    int appdb, pkg_ok;
} installed_info;
int installed_detail(const char *title_id, const char *kind, const char *content_id, installed_info *out);

// ---- what a package is and what to ask before installing it (instcheck.c) ----
typedef struct {
    pkg_meta meta;
    long long size;
    int end;                                           // PKG_END_* of a package that should end in a zip, else PKG_END_ZIP
    char name[256];                                    // as the provider names it, when it does
    char installed_version[40];
    int was_installed;                                 // INST_*: this very content, before the install
    struct { char code[24], text[300]; } q[4];         // questions: the player may say yes to them
    int nq;
    char refuse_code[24], refuse_text[300];            // "" = nothing is in the way
} inst_check;
// Reads the package's header through its link and compares it with the console's records. base_waiting says whether a title's
// full game is in the queue (NULL = none is). -1 with a reason when the link itself does not work.
int instcheck_run(const inst_source *src, int (*base_waiting)(const char *title_id), inst_check *out, char *err, size_t errlen);
void instcheck_json(const inst_check *c, sbuf *out); // the fields of an answer, without its braces
// The package's own table of checksums: 1 and the table (free it), 0 when the package has none, -1 when it could not be read.
// direct: a link that is there already, or NULL.
int instcheck_sums(const inst_source *src, const char *direct, int64_t size, unsigned char **table, size_t *len);
int ver_cmp(const char *a, const char *b); // versions such as "01.000.000" and "1.0": -1, 0, 1; 2 when one has no numbers

// ---- embedded files (assets.c, generated by tools/embed.py) ----
extern const unsigned char cacert_pem[];
extern const size_t cacert_pem_len;

// ---- live search (search.c) ----
int search_json(const char *q, const char *platform, const char *provider, int fresh, sbuf *out);
// POST /api/search/add: returns HTTP status, JSON body in out
// One fresh, ordered batch of up to 1,000 hashes. No shared or saved search verdicts.
int browse_check(int provider, const char *hashes, size_t length, sbuf *result);
int search_add(const char *provider, const char *hash, const char *magnet, const char *name, int cached,
               const char *action, sbuf *out);
