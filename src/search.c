// Live game search: Knaben API v1 (JSON) and BTDigg (HTML scan), batch cache probes for TorBox and
// Premiumize, an on-disk result/verdict cache under plat_app_dir()/search/, and adding hits to an account.
#include "search.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define HASH_LEN 41
#define CACHE_POST_BATCH 1000
#define TB_GET_BATCH 100
#define HTITLE 512
#define HURL 1024
#define HORIGIN 128
#define HFILES 8
#define HFILELEN 256
#define MAX_HITS 1200
#define KNABEN_PAGE_SIZE 300
#define VERDICT_TTL 300
#define STALE_SECS 900

typedef struct {
    char hash[HASH_LEN];
    char title[HTITLE];
    char source[16];
    char origin[HORIGIN];
    char details[HURL];
    char magnet[HURL];
    char date[32];
    char age_text[32];
    long long size_bytes; // -1 unknown
    int seeders;           // -1 unknown
    int cached;            // -1 unknown, 0 no, 1 yes
    int checked;
    char files[HFILES][HFILELEN];
    int nfiles;
} hit;

typedef struct {
    hit hits[MAX_HITS];
    int n;
    char knaben[24], btdig[24];
    long long generated_at;
} search_list;

static const char *env_or(const char *name, const char *fallback) {
    const char *v = getenv(name);
    return v && *v ? v : fallback;
}

static const char *tb_base(void) { return env_or("TORBOX_API_BASE", "https://api.torbox.app/v1/api"); }
static const char *pm_base(void) { return env_or("PM_API_BASE", "https://www.premiumize.me"); }
static const char *knaben_base(void) { return env_or("KNABEN_API_BASE", "https://api.knaben.org/v1"); }
static const char *btdig_base(void) { return env_or("BTDIG_BASE", "https://btdig.com"); }

static long long now_s(void) { return (long long)time(NULL); }

static int valid_hash(const char *h) {
    if (strlen(h) != 40) return 0;
    for (const char *p = h; *p; p++)
        if (!isdigit((unsigned char)*p) && !(*p >= 'a' && *p <= 'f')) return 0;
    return 1;
}

static void lower_copy(char *dst, size_t len, const char *src) {
    size_t i = 0;
    for (; src && src[i] && i + 1 < len; i++) dst[i] = (char)tolower((unsigned char)src[i]);
    dst[i] = 0;
}

// ---------- small JSON walking helpers (json.c is pointer based) ----------

static const char *pws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

// Iterates the members of a JSON object. cursor starts at the object's opening brace; each successful call
// leaves it at the member's comma or the object's closing brace, so the next call moves on and stops at the end.
static int obj_next(const char **cursor, char *key, size_t keylen, const char **val) {
    if (!cursor || !*cursor) return 0;
    const char *p = pws(*cursor);
    if (*p == '{' || *p == ',') p++;
    else return 0;
    p = pws(p);
    if (*p != '"') return 0;
    const char *ks = p + 1;
    const char *ke = ks;
    while (*ke && *ke != '"') {
        if (*ke == '\\' && ke[1]) ke++;
        ke++;
    }
    if (*ke != '"') return 0;
    size_t n = (size_t)(ke - ks);
    if (n >= keylen) n = keylen - 1;
    memcpy(key, ks, n);
    key[n] = 0;
    p = pws(ke + 1);
    if (*p != ':') return 0;
    p = pws(p + 1);
    *val = p;
    const char *end = json_end(p);
    if (!end) return 0;
    p = pws(end);
    if (*p != ',' && *p != '}') return 0;
    *cursor = p;
    return 1;
}

static int json_str_or_num(const char *val, char *out, size_t len) {
    out[0] = 0;
    if (!val) return 0;
    if (*val == '"') return !json_string(val, out, len) && out[0];
    if (!strncmp(val, "null", 4)) return 0;
    const char *end = json_end(val);
    if (!end || end <= val) return 0;
    size_t n = (size_t)(end - val);
    if (n >= len) n = len - 1;
    memcpy(out, val, n);
    out[n] = 0;
    return out[0] != 0;
}

static int json_valid_hash_field(const char *row, const char *key, char *out) {
    char raw[HASH_LEN];
    if (json_string(json_find(row, key), raw, sizeof raw)) return 0;
    lower_copy(out, HASH_LEN, raw);
    return valid_hash(out);
}

// ---------- disk cache ----------

static void search_dir(char *out, size_t len) { snprintf(out, len, "%s/search", plat_app_dir()); }

static void list_path(const char *q, const char *platform, char *out, size_t len) {
    char keytext[2048], hex[65];
    snprintf(keytext, sizeof keytext, "%s\n%s", q ? q : "", platform ? platform : "");
    sha256_buf(keytext, strlen(keytext), hex);
    hex[16] = 0;
    char dir[600];
    search_dir(dir, sizeof dir);
    snprintf(out, len, "%s/lists/%s.json", dir, hex);
}

static int read_file(const char *path, sbuf *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) sb_add(out, buf, n);
    fclose(f);
    return 0;
}

static void write_atomic(const char *path, const char *data, size_t len) {
    char tmp[700];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    fwrite(data, 1, len, f);
    fclose(f);
    rename(tmp, path);
}

static void search_dirs(void) {
    char dir[600];
    search_dir(dir, sizeof dir);
    mkdir_p(dir);
    char lists[700];
    snprintf(lists, sizeof lists, "%s/lists", dir);
    mkdir_p(lists);
}

// ---------- verdict cache (memory + verdicts.json) ----------

typedef struct {
    char provider[16];
    char hash[HASH_LEN];
    long long checked_at;
    int cached;
    long long size_bytes;
    char files[HFILES][HFILELEN];
    int nfiles;
} verdict;

static verdict g_v[4000];
static int g_nv;
static int g_vloaded;
static pthread_mutex_t g_vlock = PTHREAD_MUTEX_INITIALIZER;

static void verdict_file(char *out, size_t len) {
    char dir[600];
    search_dir(dir, sizeof dir);
    snprintf(out, len, "%s/verdicts.json", dir);
}

static void verdict_add_locked(const verdict *v) {
    for (int i = 0; i < g_nv; i++) {
        if (!strcmp(g_v[i].provider, v->provider) && !strcmp(g_v[i].hash, v->hash)) {
            g_v[i] = *v;
            return;
        }
    }
    if (g_nv >= (int)(sizeof g_v / sizeof g_v[0])) {
        memmove(&g_v[0], &g_v[1], sizeof(g_v[0]) * (g_nv - 1));
        g_nv--;
    }
    g_v[g_nv++] = *v;
}

static void verdict_load_locked(void) {
    if (g_vloaded) return;
    g_vloaded = 1;
    char path[700], dir[600];
    search_dir(dir, sizeof dir);
    mkdir_p(dir);
    char lists[700];
    snprintf(lists, sizeof lists, "%s/lists", dir);
    mkdir_p(lists);
    verdict_file(path, sizeof path);
    sbuf b;
    sb_init(&b);
    if (read_file(path, &b) || !b.data) {
        sb_free(&b);
        return;
    }
    const char *cursor = b.data, *val;
    char prov[32];
    while (obj_next(&cursor, prov, sizeof prov, &val)) {
        if (*val != '{') continue;
        const char *hcursor = val, *hv;
        char hash[64];
        while (obj_next(&hcursor, hash, sizeof hash, &hv)) {
            if (*hv != '{') continue;
            verdict v;
            memset(&v, 0, sizeof v);
            snprintf(v.provider, sizeof v.provider, "%s", prov);
            lower_copy(v.hash, sizeof v.hash, hash);
            v.checked_at = json_int(json_find(hv, "checked_at"), 0);
            v.cached = json_bool(json_find(hv, "cached")) == 1;
            v.size_bytes = json_num(json_find(hv, "size_bytes"), -1);
            for (const char *fe = json_array_first(json_find(hv, "files")); fe && v.nfiles < HFILES;
                 fe = json_array_next(fe)) {
                if (!json_string(fe, v.files[v.nfiles], HFILELEN) && v.files[v.nfiles][0]) v.nfiles++;
            }
            verdict_add_locked(&v);
        }
    }
    sb_free(&b);
}

static void verdict_save_locked(void) {
    search_dirs();
    sbuf out;
    sb_init(&out);
    sb_puts(&out, "{");
    int first_prov = 1;
    for (int i = 0; i < g_nv; i++) {
        int lead = 1;
        for (int j = 0; j < i; j++)
            if (!strcmp(g_v[j].provider, g_v[i].provider)) lead = 0;
        if (!lead) continue;
        if (!first_prov) sb_puts(&out, ",");
        first_prov = 0;
        sb_json_str(&out, g_v[i].provider);
        sb_puts(&out, ":{");
        int first_h = 1;
        for (int k = i; k < g_nv; k++) {
            if (strcmp(g_v[k].provider, g_v[i].provider)) continue;
            if (!first_h) sb_puts(&out, ",");
            first_h = 0;
            sb_json_str(&out, g_v[k].hash);
            sb_printf(&out, ":{\"checked_at\":%lld,\"cached\":%s,\"size_bytes\":%lld,\"files\":[",
                      g_v[k].checked_at, g_v[k].cached ? "true" : "false", g_v[k].size_bytes);
            for (int f = 0; f < g_v[k].nfiles; f++) {
                if (f) sb_puts(&out, ",");
                sb_json_str(&out, g_v[k].files[f]);
            }
            sb_puts(&out, "]}");
        }
        sb_puts(&out, "}");
    }
    sb_puts(&out, "}");
    char path[700];
    verdict_file(path, sizeof path);
    write_atomic(path, out.data ? out.data : "{}", out.len);
    sb_free(&out);
}

static int verdict_get(const char *provider, const char *hash, verdict *out) {
    pthread_mutex_lock(&g_vlock);
    verdict_load_locked();
    for (int i = 0; i < g_nv; i++)
        if (!strcmp(g_v[i].provider, provider) && !strcmp(g_v[i].hash, hash)) {
            *out = g_v[i];
            pthread_mutex_unlock(&g_vlock);
            return 1;
        }
    pthread_mutex_unlock(&g_vlock);
    return 0;
}

static void verdict_store(const char *provider, const char *hash, int cached, long long size_bytes, char files[][HFILELEN],
                          int nfiles) {
    verdict v;
    memset(&v, 0, sizeof v);
    snprintf(v.provider, sizeof v.provider, "%s", provider);
    snprintf(v.hash, sizeof v.hash, "%s", hash);
    v.checked_at = now_s();
    v.cached = cached;
    v.size_bytes = size_bytes;
    v.nfiles = nfiles < HFILES ? nfiles : HFILES;
    for (int i = 0; i < v.nfiles; i++) snprintf(v.files[i], HFILELEN, "%s", files[i]);
    pthread_mutex_lock(&g_vlock);
    verdict_load_locked();
    verdict_add_locked(&v);
    pthread_mutex_unlock(&g_vlock);
}

static void verdict_flush(void) {
    pthread_mutex_lock(&g_vlock);
    verdict_load_locked();
    verdict_save_locked();
    pthread_mutex_unlock(&g_vlock);
}

// ---------- hit parsing and serialisation ----------

static void hit_reset(hit *h) {
    memset(h, 0, sizeof *h);
    h->size_bytes = -1;
    h->seeders = -1;
    h->cached = -1;
}

static void hit_add_file(hit *h, const char *name) {
    if (!name || !name[0] || h->nfiles >= HFILES) return;
    snprintf(h->files[h->nfiles], HFILELEN, "%s", name);
    h->nfiles++;
}

static void add_hit(search_list *list, const hit *h) {
    if (list->n >= MAX_HITS) return;
    for (int i = 0; i < list->n; i++)
        if (!strcmp(list->hits[i].hash, h->hash)) return; // dedupe by hash, earlier (Knaben) wins
    list->hits[list->n++] = *h;
}

static void hit_json(sbuf *b, const hit *h) {
    sb_puts(b, "{");
    sb_puts(b, "\"hash\":"); sb_json_str(b, h->hash);
    sb_puts(b, ",\"title\":"); sb_json_str(b, h->title);
    sb_puts(b, ",\"source\":"); sb_json_str(b, h->source);
    sb_puts(b, ",\"origin\":"); sb_json_str(b, h->origin[0] ? h->origin : h->source);
    sb_printf(b, ",\"size_bytes\":%lld", h->size_bytes >= 0 ? h->size_bytes : (long long)-1);
    if (h->size_bytes < 0) {
        // replace "-1" with null
        b->len -= 2;
        b->data[b->len] = 0;
        sb_puts(b, "null");
    }
    sb_printf(b, ",\"seeders\":%d", h->seeders >= 0 ? h->seeders : -1);
    if (h->seeders < 0) {
        b->len -= 2;
        b->data[b->len] = 0;
        sb_puts(b, "null");
    }
    sb_puts(b, ",\"date\":");
    if (h->date[0]) sb_json_str(b, h->date); else sb_puts(b, "null");
    sb_puts(b, ",\"details\":");
    if (h->details[0]) sb_json_str(b, h->details); else sb_puts(b, "null");
    sb_puts(b, ",\"magnet\":");
    if (h->magnet[0]) sb_json_str(b, h->magnet); else sb_puts(b, "null");
    sb_puts(b, ",\"cached\":");
    if (h->checked) sb_puts(b, h->cached > 0 ? "true" : "false"); else sb_puts(b, "null");
    sb_printf(b, ",\"checked\":%s", h->checked ? "true" : "false");
    if (h->nfiles > 0) {
        sb_puts(b, ",\"files\":[");
        for (int i = 0; i < h->nfiles; i++) {
            if (i) sb_puts(b, ",");
            sb_json_str(b, h->files[i]);
        }
        sb_puts(b, "]");
    }
    if (h->age_text[0]) {
        sb_puts(b, ",\"age_text\":");
        sb_json_str(b, h->age_text);
    }
    sb_puts(b, "}");
}

static void parse_hit_row(const char *row, hit *h) {
    hit_reset(h);
    if (json_valid_hash_field(row, "hash", h->hash)) {
        json_string(json_find(row, "title"), h->title, sizeof h->title);
        json_string(json_find(row, "source"), h->source, sizeof h->source);
        json_string(json_find(row, "origin"), h->origin, sizeof h->origin);
        json_string(json_find(row, "details"), h->details, sizeof h->details);
        json_string(json_find(row, "magnet"), h->magnet, sizeof h->magnet);
        json_string(json_find(row, "date"), h->date, sizeof h->date);
        json_string(json_find(row, "age_text"), h->age_text, sizeof h->age_text);
        h->size_bytes = json_num(json_find(row, "size_bytes"), -1);
        h->seeders = (int)json_num(json_find(row, "seeders"), -1);
        h->checked = json_bool(json_find(row, "checked")) == 1;
        int cb = json_bool(json_find(row, "cached"));
        h->cached = cb >= 0 ? cb : -1;
        for (const char *fe = json_array_first(json_find(row, "files")); fe && h->nfiles < HFILES;
             fe = json_array_next(fe)) {
            char name[HFILELEN];
            if (!json_string(fe, name, sizeof name)) hit_add_file(h, name);
        }
    } else {
        h->hash[0] = 0;
    }
}

static void response_json(sbuf *out, const char *query, const char *platform, const char *provider, int cached_from_cache,
                          long long generated_at, int stale, const char *knaben, const char *btdig, const search_list *list) {
    sb_puts(out, "{\"ok\":true,\"query\":");
    sb_json_str(out, query ? query : "");
    sb_puts(out, ",\"platform\":");
    sb_json_str(out, platform ? platform : "");
    sb_puts(out, ",\"provider\":");
    sb_json_str(out, provider ? provider : "");
    sb_printf(out, ",\"cached_from_cache\":%s,\"generated_at\":%lld,\"stale\":%s,\"sources\":{\"knaben\":",
              cached_from_cache ? "true" : "false", generated_at, stale ? "true" : "false");
    sb_json_str(out, knaben && knaben[0] ? knaben : "skipped");
    sb_puts(out, ",\"btdig\":");
    sb_json_str(out, btdig && btdig[0] ? btdig : "skipped");
    sb_puts(out, "},\"hits\":[");
    for (int i = 0; i < list->n; i++) {
        if (i) sb_puts(out, ",");
        hit_json(out, &list->hits[i]);
    }
    sb_puts(out, "]}");
}

// ---------- Knaben ----------

static int knaben_fetch(const char *q, int size, search_list *list) {
    if (size <= 0 || size > MAX_HITS) size = MAX_HITS;
    char base[512];
    snprintf(base, sizeof base, "%s", knaben_base());
    int from = 0;
    while (from < size && list->n < MAX_HITS) {
        int page_size = size - from;
        if (page_size > KNABEN_PAGE_SIZE) page_size = KNABEN_PAGE_SIZE;
        sbuf req;
        sb_init(&req);
        sb_puts(&req, "{\"query\":");
        sb_json_str(&req, q);
        sb_printf(&req,
                  ",\"search_field\":\"title\",\"search_type\":\"100%%\",\"categories\":[7000000,7015000],"
                  "\"order_by\":\"seeders\",\"order_direction\":\"desc\",\"from\":%d,\"size\":%d,"
                  "\"hide_unsafe\":false,\"hide_xxx\":true}",
                  from, page_size);
        sbuf body;
        sb_init(&body);
        char err[200] = "";
        int status = 0;
        for (int attempt = 0; attempt < 2; attempt++) {
            body.len = 0;
            if (body.data) body.data[0] = 0;
            status = net_request_json("POST", base, NULL, req.data, 8000, &body, err, sizeof err);
            if (status && status < 500) break;
            if (attempt == 0) plat_sleep_ms(200);
        }
        sb_free(&req);
        if (!status || status >= 400) {
            sb_free(&body);
            return status == 0 ? 0 : status;
        }
        int rows = 0;
        const char *hits = body.data ? json_find(body.data, "hits") : NULL;
        for (const char *row = json_array_first(hits); row; row = json_array_next(row)) {
            rows++;
            hit h;
            hit_reset(&h);
            if (json_valid_hash_field(row, "hash", h.hash)) {
                json_string(json_find(row, "title"), h.title, sizeof h.title);
                snprintf(h.source, sizeof h.source, "knaben");
                char origin[HORIGIN] = "";
                json_string(json_find(row, "tracker"), origin, sizeof origin);
                if (!origin[0]) json_string(json_find(row, "origin"), origin, sizeof origin);
                snprintf(h.origin, sizeof h.origin, "%s", origin);
                h.size_bytes = json_num(json_find(row, "bytes"), json_num(json_find(row, "size"), -1));
                h.seeders = (int)json_num(json_find(row, "seeders"), -1);
                json_string(json_find(row, "date"), h.date, sizeof h.date);
                json_string(json_find(row, "details"), h.details, sizeof h.details);
                if (json_string(json_find(row, "magnetUrl"), h.magnet, sizeof h.magnet)) {
                    // some rows keep the magnet under links[]
                    for (const char *l = json_array_first(json_find(row, "links")); l; l = json_array_next(l)) {
                        char link[512];
                        if (!json_string(l, link, sizeof link) && !strncmp(link, "magnet:", 7)) {
                            snprintf(h.magnet, sizeof h.magnet, "%s", link);
                            break;
                        }
                    }
                }
                add_hit(list, &h);
            }
        }
        sb_free(&body);
        if (rows < page_size) break;
        from += rows;
    }
    return 200;
}

// ---------- BTDigg ----------

static void entity_decode(const char *in, size_t len, char *out, size_t outlen) {
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < outlen;) {
        if (in[i] == '&') {
            size_t semi = i + 1;
            while (semi < len && in[semi] != ';' && semi - i < 10) semi++;
            if (semi < len && in[semi] == ';') {
                char ent[16];
                size_t n = semi - i - 1;
                if (n < sizeof ent) {
                    memcpy(ent, in + i + 1, n);
                    ent[n] = 0;
                    int ch = -1;
                    if (!strcmp(ent, "amp")) ch = '&';
                    else if (!strcmp(ent, "lt")) ch = '<';
                    else if (!strcmp(ent, "gt")) ch = '>';
                    else if (!strcmp(ent, "quot")) ch = '"';
                    else if (!strcmp(ent, "apos") || !strcmp(ent, "#39")) ch = '\'';
                    else if (!strcmp(ent, "nbsp")) ch = ' ';
                    else if (ent[0] == '#') {
                        if (ent[1] == 'x' || ent[1] == 'X') ch = (int)strtol(ent + 2, NULL, 16);
                        else ch = atoi(ent + 1);
                    }
                    if (ch >= 0) {
                        if (ch < 0x80) {
                            if (o + 1 < outlen) out[o++] = (char)ch;
                        } else if (ch < 0x800) {
                            if (o + 2 < outlen) out[o++] = (char)(0xc0 | (ch >> 6)), out[o++] = (char)(0x80 | (ch & 63));
                        } else {
                            if (o + 3 < outlen)
                                out[o++] = (char)(0xe0 | (ch >> 12)), out[o++] = (char)(0x80 | ((ch >> 6) & 63)),
                                out[o++] = (char)(0x80 | (ch & 63));
                        }
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        if (outlen > 1) out[o++] = in[i];
        i++;
    }
    out[o] = 0;
}

static void strip_tags(const char *in, size_t len, char *out, size_t outlen) {
    size_t o = 0;
    int in_tag = 0;
    for (size_t i = 0; i < len && o + 1 < outlen; i++) {
        if (in[i] == '<') {
            in_tag = 1;
            continue;
        }
        if (in[i] == '>' && in_tag) {
            in_tag = 0;
            continue;
        }
        if (!in_tag) out[o++] = in[i];
    }
    out[o] = 0;
}

static const char *current_class_match(const char *p, const char *end, const char *cls, size_t clen);
static void find_class_text(const char *start, const char *end, const char *cls, char *out, size_t outlen) {
    out[0] = 0;
    size_t clen = strlen(cls);
    for (const char *p = start; p < end && p != NULL; p++) {
        if (*p != 'c') continue;
        const char *hitp = current_class_match(p, end, cls, clen);
        if (hitp) {
            const char *gt = memchr(hitp, '>', (size_t)(end - hitp));
            if (!gt) return;
            const char *lt = memchr(gt + 1, '<', (size_t)(end - gt - 1));
            if (!lt) return;
            char raw[128];
            strip_tags(gt + 1, (size_t)(lt - gt - 1), raw, sizeof raw);
            strip_tags(raw, strlen(raw), out, outlen);
            char dec[128];
            entity_decode(out, strlen(out), dec, sizeof dec);
            snprintf(out, outlen, "%s", dec);
            return;
        }
    }
}

// helper avoided in C: find `class="cls"` in [p,end)
static const char *current_class_match(const char *p, const char *end, const char *cls, size_t clen) {
    if ((size_t)(end - p) < 8 + clen) return NULL;
    if (memcmp(p, "class=\"", 7)) return NULL;
    if (memcmp(p + 7, cls, clen)) return NULL;
    if (p[7 + clen] != '"') return NULL;
    return p;
}

static long long parse_human_size(const char *text) {
    if (!text || !text[0]) return -1;
    char *end;
    double v = strtod(text, &end);
    if (end == text || v <= 0) return -1;
    while (*end == ' ') end++;
    double mult = 1;
    if (!strncasecmp(end, "tb", 2)) mult = 1024.0 * 1024 * 1024 * 1024;
    else if (!strncasecmp(end, "gb", 2)) mult = 1024.0 * 1024 * 1024;
    else if (!strncasecmp(end, "mb", 2)) mult = 1024.0 * 1024;
    else if (!strncasecmp(end, "kb", 2)) mult = 1024.0;
    else if (*end && !strncasecmp(end, "b", 1)) mult = 1;
    return (long long)(v * mult);
}

static int btdig_fetch_page(const char *query, int page, search_list *list, int *rate_limit_hint) {
    char qenc[1024], url[1600];
    url_encode(query, qenc, sizeof qenc);
    snprintf(url, sizeof url, "%s/search?q=%s&p=%d", btdig_base(), qenc, page);
    sbuf body;
    sb_init(&body);
    int status = net_get_within(url, 5000, &body);
    if (status != 200 || !body.data) {
        sb_free(&body);
        return status ? status : 0;
    }
    if (!strstr(body.data, "class=\"torrent_name\"") && strstr(body.data, "Too Many Requests")) {
        sb_free(&body);
        return 429; // BTDigg answers its rate-limit page with HTTP 200
    }
    if (rate_limit_hint) *rate_limit_hint = 0;
    int found = 0;
    const char *scan = body.data;
    for (;;) {
        const char *m = strstr(scan, "class=\"torrent_name\"");
        if (!m) break;
        const char *a = strstr(m, "<a");
        if (!a) break;
        const char *href = strstr(a, "href=\"");
        if (!href || href > m + 600) {
            scan = m + 1;
            continue;
        }
        href += 6;
        const char *hend = strchr(href, '"');
        if (!hend) break;
        const char *gt = strchr(hend, '>');
        if (!gt) break;
        const char *aend = strstr(gt, "</a>");
        if (!aend) break;
        char hrefbuf[HURL];
        size_t hn = (size_t)(hend - href);
        if (hn >= sizeof hrefbuf) hn = sizeof hrefbuf - 1;
        memcpy(hrefbuf, href, hn);
        hrefbuf[hn] = 0;
        // hash is the 40-hex segment in the href
        hit h;
        hit_reset(&h);
        for (const char *p = hrefbuf; *p && !h.hash[0]; p++) {
            if ((p == hrefbuf || p[-1] == '/' || p[-1] == '-' || p[-1] == '_') && isxdigit((unsigned char)p[0])) {
                char cand[HASH_LEN];
                size_t i = 0;
                for (; i < 40 && p[i] && isxdigit((unsigned char)p[i]); i++) cand[i] = (char)tolower((unsigned char)p[i]);
                cand[i] = 0;
                if (valid_hash(cand)) snprintf(h.hash, sizeof h.hash, "%s", cand);
            }
        }
        if (!h.hash[0]) {
            scan = aend + 4;
            continue;
        }
        char rawtitle[HTITLE], notags[HTITLE];
        size_t tn = (size_t)(aend - gt - 1);
        strip_tags(gt + 1, tn, notags, sizeof notags);
        entity_decode(notags, strlen(notags), rawtitle, sizeof rawtitle);
        snprintf(h.title, sizeof h.title, "%s", rawtitle);
        snprintf(h.source, sizeof h.source, "btdig");
        snprintf(h.origin, sizeof h.origin, "BTDigg");
        if (hrefbuf[0] == '/') snprintf(h.details, sizeof h.details, "%s%s", btdig_base(), hrefbuf);
        else snprintf(h.details, sizeof h.details, "%s", hrefbuf);
        char dn[HTITLE * 2];
        url_encode(h.title, dn, sizeof dn);
        snprintf(h.magnet, sizeof h.magnet, "magnet:?xt=urn:btih:%s&dn=%s", h.hash, dn);
        const char *nextrow = strstr(aend, "class=\"torrent_name\"");
        const char *rowend = nextrow ? nextrow : aend + strlen(aend);
        if ((size_t)(rowend - aend) > 4000) rowend = aend + 4000;
        char sztext[64], agetext[64];
        find_class_text(aend, rowend, "torrent_size", sztext, sizeof sztext);
        if (sztext[0]) h.size_bytes = parse_human_size(sztext);
        find_class_text(aend, rowend, "torrent_age", agetext, sizeof agetext);
        if (agetext[0]) snprintf(h.age_text, sizeof h.age_text, "%s", agetext);
        add_hit(list, &h);
        found++;
        scan = aend + 4;
    }
    sb_free(&body);
    return found ? 200 : 201; // 201 = ok, no rows (stop paging)
}

static int btdig_fetch(const char *q, search_list *list) {
    char queries[3][1024];
    int nq = 0;
    if (strlen(q) < 900) {
        snprintf(queries[nq++], sizeof queries[0], "%s ffpfsc", q);
        snprintf(queries[nq++], sizeof queries[0], "%s ffpkg", q);
        char low[1024];
        lower_copy(low, sizeof low, q);
        if (strstr(low, "ps5")) snprintf(queries[nq++], sizeof queries[0], "%s", q);
    }
    int ok_status = 200, all_fail = 1;
    for (int i = 0; i < nq; i++) {
        int rate_hint = 0;
        int st = btdig_fetch_page(queries[i], 0, list, &rate_hint);
        if (st == 200 || st == 201) {
            all_fail = 0;
            if (i + 1 < nq) plat_sleep_ms(600); // one request at a time: BTDigg rate-limits bursts
            continue;
        }
        ok_status = st;
        // Rate limiting or a site failure applies to every variant: stop asking instead of making it worse.
        break;
    }
    if (all_fail) return ok_status;
    return 200;
}

// ---------- cache probing ----------

typedef struct { const char *q; search_list *list; int status; } bt_job;
static void *btdig_job(void *arg) {
    bt_job *j = arg;
    j->status = btdig_fetch(j->q, j->list);
    return NULL;
}

static void tb_sleep_gap(int64_t *last_ms, long gap_ms) {
    int64_t wait = *last_ms + gap_ms - plat_now_ms();
    if (*last_ms && wait > 0) plat_sleep_ms((int)wait);
    *last_ms = plat_now_ms();
}

static int tb_request(const char *method, const char *url, const char *key, const char *json, sbuf *body, int64_t *last_ms) {
    int status = 0;
    char err[200] = "";
    for (int attempt = 0; attempt < 2; attempt++) {
        tb_sleep_gap(last_ms, 250);
        body->len = 0;
        if (body->data) body->data[0] = 0;
        status = net_request_json(method, url, key, json, 8000, body, err, sizeof err);
        if (status == 0 || status >= 500) {
            if (attempt == 0) plat_sleep_ms(300);
            continue;
        }
        break;
    }
    return status;
}

// Index the object once. Looking up each hash in the original JSON rescans all preceding file
// lists, especially costly for misses. Rows borrow the reply until the next network request.
typedef struct { char hash[HASH_LEN + 1]; const char *row; } tb_entry;

static int tb_compare(const void *a, const void *b) {
    return strcasecmp(((const tb_entry *)a)->hash, ((const tb_entry *)b)->hash);
}

static int tb_rows(const char *body, char hashes[][HASH_LEN], int count, const char **rows) {
    if (!body || !json_end(body) || json_bool(json_find(body, "success")) != 1) return 0;
    const char *data = json_find(body, "data");
    if (!data) return 0;
    memset(rows, 0, count * sizeof *rows);
    if (!strncmp(data, "null", 4)) return 1;
    if (*data != '{') return 0;
    if (*pws(data + 1) == '}') return 1;

    tb_entry *index = malloc(count * sizeof *index);
    if (!index) return 0;
    int n = 0;
    while (n < count && obj_next(&data, index[n].hash, sizeof index[n].hash, &index[n].row)) ++n;
    if (*data != '}') {
        free(index);
        return 0;
    }
    qsort(index, n, sizeof *index, tb_compare);
    for (int i = 0; i < count; ++i) {
        tb_entry key;
        memcpy(key.hash, hashes[i], HASH_LEN);
        const tb_entry *match = bsearch(&key, index, n, sizeof *index, tb_compare);
        if (match) rows[i] = match->row;
    }
    free(index);
    return 1;
}

// Search and Browse use the same bulk POST. Only a rejected POST switches the rest of this
// batch to URL-sized GETs. Consume each reply before reusing its buffer.
typedef void (*tb_consumer)(char hashes[][HASH_LEN], const char **rows, int count, void *ctx);

static int tb_lookup(const char *key, char hashes[][HASH_LEN], int count, int64_t *last_ms,
                     tb_consumer consume, void *ctx) {
    sbuf request, reply;
    sb_init(&request);
    sb_init(&reply);
    const char *rows[CACHE_POST_BATCH];
    char url[512];
    snprintf(url, sizeof url, "%s/torrents/checkcached?format=object&list_files=true", tb_base());
    int status = 502;
    if (sb_puts(&request, "{\"hashes\":[")) goto done;
    for (int i = 0; i < count; ++i)
        if (sb_printf(&request, "%s\"%s\"", i ? "," : "", hashes[i])) goto done;
    if (sb_puts(&request, "]}")) goto done;
    status = tb_request("POST", url, key, request.data, &reply, last_ms);
    if (status == 400 || status == 404 || status == 405 || status == 413 || status == 415 || status == 422 || status == 501) {
        for (int at = 0; at < count; at += TB_GET_BATCH) {
            int n = count - at < TB_GET_BATCH ? count - at : TB_GET_BATCH;
            sb_free(&request);
            status = 502;
            if (sb_printf(&request, "%s/torrents/checkcached?hash=", tb_base())) goto done;
            for (int i = 0; i < n; ++i)
                if (sb_printf(&request, "%s%s", i ? "%2C" : "", hashes[at + i])) goto done;
            if (sb_puts(&request, "&format=object&list_files=true")) goto done;
            status = tb_request("GET", request.data, key, NULL, &reply, last_ms);
            if (status != 200) break;
            if (!tb_rows(reply.data, hashes + at, n, rows)) { status = 502; break; }
            consume(hashes + at, rows, n, ctx);
        }
    } else if (status == 200) {
        if (tb_rows(reply.data, hashes, count, rows)) consume(hashes, rows, count, ctx);
        else status = 502;
    }
done:
    sb_free(&reply);
    sb_free(&request);
    return status;
}

static void browse_tb_rows(char hashes[][HASH_LEN], const char **rows, int count, void *ctx) {
    (void)hashes;
    sbuf *result = ctx;
    for (int i = 0; i < count; ++i) {
        const char *row = rows[i];
        const char *flag = row ? json_find(row, "cached") : NULL;
        if (result->len > 1) sb_puts(result, ","); // also separates consecutive GET replies
        if (!row || *row != '{' || (flag && json_bool(flag) != 1)) {
            sb_puts(result, "null");
            continue;
        }
        sb_puts(result, "[");
        int shown = 0;
        for (const char *file = json_array_first(json_find(row, "files")); file && shown < 4; file = json_array_next(file)) {
            char name[HFILELEN] = "";
            if (*file == '{') {
                if (json_string(json_find(file, "short_name"), name, sizeof name))
                    json_string(json_find(file, "name"), name, sizeof name);
            } else json_string(file, name, sizeof name);
            if (!name[0]) continue;
            if (shown++) sb_puts(result, ",");
            sb_json_str(result, name);
        }
        sb_puts(result, "]");
    }
}

// Browse checks every hash, including those Live Search has seen. Keep these replies scoped to the
// account making this request. A malformed or partial reply must never turn into a cache hit.
int browse_check(int provider, const char *hashes, size_t length, sbuf *result) {
    if ((provider != PROV_TORBOX && provider != PROV_PM) || !hashes || !length || length > CACHE_POST_BATCH * 40 || length % 40)
        return 400;
    const int64_t started = plat_now_ms();
    int count = (int)(length / 40);
    char batch[CACHE_POST_BATCH][HASH_LEN];
    for (int i = 0; i < count; ++i) {
        memcpy(batch[i], hashes + i * 40, 40);
        batch[i][40] = 0;
        if (!valid_hash(batch[i])) return 400;
    }

    char key[256] = "";
    if (cred_get(provider, key, sizeof key)) return 401;
    int status = 0, ok = 0;
    // null = miss, an array = hit (possibly without a file preview). Never forward provider links.
    sb_puts(result, "[");
    if (provider == PROV_TORBOX) {
        int64_t last = 0;
        status = tb_lookup(key, batch, count, &last, browse_tb_rows, result);
        ok = status == 200;
    } else {
        char url[512];
        sbuf request, reply;
        sb_init(&request);
        sb_init(&reply);
        for (int i = 0; i < count; ++i) sb_printf(&request, "%sitems%%5B%%5D=%s", i ? "&" : "", batch[i]);
        snprintf(url, sizeof url, "%s/api/cache/check", pm_base());
        char err[200] = "", state[32] = "";
        status = net_form_within(url, key, request.data, 12000, &reply, err, sizeof err);
        if (status == 200 && reply.data && json_end(reply.data) &&
            !json_string(json_find(reply.data, "status"), state, sizeof state) && !strcmp(state, "success")) {
            const char *item = json_array_first(json_find(reply.data, "response"));
            const char *file = json_array_first(json_find(reply.data, "filename"));
            int i = 0;
            while (item && i < count && json_bool(item) >= 0) {
                if (i++) sb_puts(result, ",");
                if (json_bool(item)) {
                    char name[HFILELEN] = "";
                    sb_puts(result, "[");
                    if (file && !json_string(file, name, sizeof name) && name[0]) sb_json_str(result, name);
                    sb_puts(result, "]");
                } else sb_puts(result, "null");
                if (file) file = json_array_next(file);
                item = json_array_next(item);
            }
            ok = i == count && !item;
        }
        sb_free(&request);
        sb_free(&reply);
    }
    sb_puts(result, "]");
    char current[256] = "";
    if (cred_get(provider, current, sizeof current) || strcmp(key, current)) {
        ok = 0;
        status = 401;
    }
    memset(current, 0, sizeof current);
    memset(key, 0, sizeof key);
    const int response = ok ? 200 : status == 401 || status == 403 || status == 429 ? status : 502;
    plat_log("browse cache: %s count=%d upstream=%d response=%d bytes=%zu ms=%lld",
             provider == PROV_TORBOX ? "TorBox" : "Premiumize", count, status, response,
             result->len, (long long)(plat_now_ms() - started));
    return response;
}

static void search_tb_rows(char hashes[][HASH_LEN], const char **rows, int nh, void *ctx) {
    int *changed = ctx;
    for (int i = 0; i < nh; i++) {
        int cached = 0;
        long long size = -1;
        char files[HFILES][HFILELEN];
        memset(files, 0, sizeof files);
        int nfiles = 0;
        const char *row = rows[i];
        if (row && *row == '{') {
            // TorBox object replies list cached torrents by hash without a cached member; an explicit
            // cached:false is respected when present. Hashes absent from data are uncached.
            int cf = json_bool(json_find(row, "cached"));
            cached = cf != 0;
            size = json_num(json_find(row, "size"), json_num(json_find(row, "size_bytes"), -1));
            for (const char *fe = json_array_first(json_find(row, "files")); fe && nfiles < HFILES;
                 fe = json_array_next(fe)) {
                char name[HFILELEN] = "";
                if (*fe == '{') {
                    if (!json_string(json_find(fe, "name"), name, sizeof name)) {
                    } else if (!json_string(json_find(fe, "short_name"), name, sizeof name)) {
                    }
                } else if (!json_string(fe, name, sizeof name)) {
                }
                if (name[0]) snprintf(files[nfiles++], HFILELEN, "%s", name);
            }
        }
        verdict_store("torbox", hashes[i], cached, size, files, nfiles);
        *changed = 1;
    }
}

static void tb_probe(const char *key, search_list *list, int ignore_ttl) {
    static int64_t last_ms;
    int pending[MAX_HITS], np = 0;
    for (int i = 0; i < list->n; i++) {
        if (!strcmp(list->hits[i].source, "") || !valid_hash(list->hits[i].hash)) continue;
        verdict v;
        if (!ignore_ttl && verdict_get("torbox", list->hits[i].hash, &v) && now_s() - v.checked_at < VERDICT_TTL) continue;
        pending[np++] = i;
    }
    int changed = 0;
    for (int at = 0; at < np; at += CACHE_POST_BATCH) {
        int nh = np - at < CACHE_POST_BATCH ? np - at : CACHE_POST_BATCH;
        char hashes[CACHE_POST_BATCH][HASH_LEN];
        for (int i = 0; i < nh; i++)
            snprintf(hashes[i], HASH_LEN, "%s", list->hits[pending[at + i]].hash);
        int status = tb_lookup(key, hashes, nh, &last_ms, search_tb_rows, &changed);
        if (status == 401 || status == 403 || status == 429) break;
    }
    if (changed) verdict_flush();
}

static void pm_probe(search_list *list, int ignore_ttl) {
    char key[256];
    if (cred_get(PROV_PM, key, sizeof key)) return;
    static int64_t last_ms;
    int stop = 0;
    int changed = 0;
    int pending[MAX_HITS], np = 0;
    for (int i = 0; i < list->n; i++) {
        verdict v;
        if (!ignore_ttl && verdict_get("premiumize", list->hits[i].hash, &v) && now_s() - v.checked_at < VERDICT_TTL) continue;
        pending[np++] = i;
    }
    for (int at = 0; at < np && !stop; at += CACHE_POST_BATCH) {
        int nh = np - at < CACHE_POST_BATCH ? np - at : CACHE_POST_BATCH;
        char hashes[CACHE_POST_BATCH][HASH_LEN];
        sbuf form;
        sb_init(&form);
        for (int i = 0; i < nh; i++) {
            snprintf(hashes[i], HASH_LEN, "%s", list->hits[pending[at + i]].hash);
            if (i) sb_puts(&form, "&");
            sb_printf(&form, "items%%5B%%5D=%s", hashes[i]);
        }
        char url[512];
        snprintf(url, sizeof url, "%s/api/cache/check", pm_base());
        sbuf body;
        sb_init(&body);
        int status = 0;
        char err[200];
        for (int attempt = 0; attempt < 2; attempt++) {
            int64_t wait = last_ms + 150 - plat_now_ms();
            if (last_ms && wait > 0) plat_sleep_ms((int)wait);
            last_ms = plat_now_ms();
            body.len = 0;
            if (body.data) body.data[0] = 0;
            status = net_form_within(url, key, form.data ? form.data : "", 8000, &body, err, sizeof err);
            if (status == 0 || status >= 500) {
                if (attempt == 0) plat_sleep_ms(300);
                continue;
            }
            break;
        }
        sb_free(&form);
        if (status == 429 || status == 401 || status == 403) {
            sb_free(&body);
            stop = 1;
            break;
        }
        if (status == 200 && body.data) {
            char st[24] = "";
            json_string(json_find(body.data, "status"), st, sizeof st);
            const char *resp = json_find(body.data, "response");
            const char *filesz = json_find(body.data, "filesize");
            const char *fname = json_find(body.data, "filename");
            int count = 0;
            for (const char *e = json_array_first(resp); e; e = json_array_next(e)) count++;
            if (!strcmp(st, "success") && count == nh) {
                int valid = 1;
                for (const char *e = json_array_first(resp); e; e = json_array_next(e))
                    if (json_bool(e) < 0) valid = 0;
                if (valid) {
                    const char *fe = json_array_first(filesz);
                    const char *ne = json_array_first(fname);
                    const char *re = json_array_first(resp);
                    for (int i = 0; i < nh; i++) {
                        int cached = re && json_bool(re) == 1;
                        long long size = -1;
                        char files[HFILES][HFILELEN];
                        memset(files, 0, sizeof files);
                        int nfiles = 0;
                        if (cached && fe) size = json_num(fe, -1);
                        if (cached && ne) {
                            char nm[HFILELEN];
                            if (!json_string(ne, nm, sizeof nm) && nm[0]) snprintf(files[nfiles++], HFILELEN, "%s", nm);
                        }
                        verdict_store("premiumize", hashes[i], cached, size, files, nfiles);
                        changed = 1;
                        if (re) re = json_array_next(re);
                        if (fe) fe = json_array_next(fe);
                        if (ne) ne = json_array_next(ne);
                    }
                }
            }
        }
        sb_free(&body);
    }
    memset(key, 0, sizeof key);
    if (changed) verdict_flush();
}

static void apply_verdicts(search_list *list, const char *provider) {
    for (int i = 0; i < list->n; i++) {
        list->hits[i].checked = 0;
        list->hits[i].cached = -1;
        if (!provider || !provider[0] || !strcmp(provider, "realdebrid")) continue;
        verdict v;
        if (!verdict_get(provider, list->hits[i].hash, &v)) continue;
        if (now_s() - v.checked_at >= VERDICT_TTL) continue;
        list->hits[i].checked = 1;
        list->hits[i].cached = v.cached ? 1 : 0;
        if (v.size_bytes > 0) list->hits[i].size_bytes = v.size_bytes;
        if (v.nfiles > 0) {
            list->hits[i].nfiles = v.nfiles < HFILES ? v.nfiles : HFILES;
            for (int f = 0; f < list->hits[i].nfiles; f++)
                snprintf(list->hits[i].files[f], HFILELEN, "%s", v.files[f]);
        }
    }
}

// ---------- saved list files ----------

static int load_list_file(const char *path, search_list *list, char *query, size_t qlen, char *platform, size_t plen,
                          char *knaben, size_t klen, char *btdig, size_t blen, long long *generated_at) {
    sbuf b;
    sb_init(&b);
    if (read_file(path, &b) || !b.data) {
        sb_free(&b);
        return 0;
    }
    json_string(json_find(b.data, "query"), query, qlen);
    json_string(json_find(b.data, "platform"), platform, plen);
    const char *src = json_find(b.data, "sources");
    json_string(json_find(src, "knaben"), knaben, klen);
    json_string(json_find(src, "btdig"), btdig, blen);
    *generated_at = json_num(json_find(b.data, "generated_at"), 0);
    list->n = 0;
    for (const char *row = json_array_first(json_find(b.data, "hits")); row; row = json_array_next(row)) {
        if (list->n >= MAX_HITS) break;
        hit h;
        parse_hit_row(row, &h);
        if (h.hash[0]) list->hits[list->n++] = h;
    }
    sb_free(&b);
    return 1;
}

static void save_list_file(const char *path, const char *query, const char *platform, const search_list *list) {
    search_dirs();
    sbuf out;
    sb_init(&out);
    sb_puts(&out, "{\"ok\":true,\"query\":");
    sb_json_str(&out, query);
    sb_puts(&out, ",\"platform\":");
    sb_json_str(&out, platform);
    sb_printf(&out, ",\"generated_at\":%lld,\"sources\":{\"knaben\":", list->generated_at);
    sb_json_str(&out, list->knaben[0] ? list->knaben : "skipped");
    sb_puts(&out, ",\"btdig\":");
    sb_json_str(&out, list->btdig[0] ? list->btdig : "skipped");
    sb_puts(&out, "},\"hits\":[");
    for (int i = 0; i < list->n; i++) {
        hit h = list->hits[i];
        h.checked = 0;
        h.cached = -1;
        h.nfiles = list->hits[i].nfiles;
        if (i) sb_puts(&out, ",");
        hit_json(&out, &h);
    }
    sb_puts(&out, "]}");
    write_atomic(path, out.data ? out.data : "{}", out.len);
    sb_free(&out);
}

static void source_word(int status, char *out, size_t len) {
    if (status == 200 || status == 201) snprintf(out, len, "ok");
    else if (status == 0) snprintf(out, len, "timeout");
    else if (status == 429) snprintf(out, len, "rate-limited");
    else snprintf(out, len, "error");
}

#include "shelf_ru.h"

int search_json(const char *q, const char *platform, const char *provider, int fresh, sbuf *out) {
    const int64_t started_ms = plat_now_ms();
    if (!q) q = "";
    if (!platform) platform = "";
    if (!provider) provider = "";
    if (strcmp(platform, "ps5") && strcmp(platform, "ps4")) platform = "";
    int known_provider = prov_find(provider);
    if (known_provider < 0) provider = "";
    char listfile[800];
    char scoped[1100];snprintf(scoped,sizeof scoped,"shelf6:%s",q);list_path(scoped, platform, listfile, sizeof listfile);
    search_dirs();
    char lastpath[700], ldir[600];
    search_dir(ldir, sizeof ldir);
    snprintf(lastpath, sizeof lastpath, "%s/last.json", ldir);

    search_list *list = calloc(1, sizeof *list);
    if (!list) {
        sb_puts(out, "{\"ok\":false,\"error\":\"out of memory\"}");
        return 502;
    }
    char lq[1024] = "", lp[16] = "", lk[24] = "", lb[24] = "";
    long long gen_at = 0;
    if (!fresh && load_list_file(listfile, list, lq, sizeof lq, lp, sizeof lp, lk, sizeof lk, lb, sizeof lb, &gen_at)) {
        apply_verdicts(list, provider);
        long long now = now_s();
        response_json(out, q, platform, provider, 1, gen_at, now - gen_at > STALE_SECS, lk, lb, list);
        write_atomic(lastpath, out->data ? out->data : "{}", out->len);
        plat_log("search: \"%.200s\" platform=%s provider=%s fresh=%d saved=1 %lld ms knaben=%s btdig=%s hits=%d",
                 q, platform, provider[0] ? provider : "-", fresh, (long long)(plat_now_ms() - started_ms),
                 lk[0] ? lk : "-", lb[0] ? lb : "-", list->n);
        free(list);
        return 200;
    }

    list->generated_at = now_s();
    snprintf(list->knaben, sizeof list->knaben, "skipped");
    snprintf(list->btdig, sizeof list->btdig, "skipped");
    shelf_job ru={q[0]?q:(!strcmp(platform,"ps4")?"PS4":"PS5"),calloc(1,sizeof(search_list)),0};
    pthread_t ru_thread;
    int ru_started=ru.list && pthread_create(&ru_thread,NULL,shelf_fetch,&ru)==0;
    int kn_status = 202, bt_status = 202;
    if (!q[0]) {
        char query[128];
        if (!strcmp(platform, "ps4")) snprintf(query, sizeof query, "PS4 PKG");
        else snprintf(query, sizeof query, "PS5");
        kn_status = knaben_fetch(query, MAX_HITS-210, list);
        source_word(kn_status, list->knaben, sizeof list->knaben);
    } else {
        // Typed searches ask Knaben and BTDigg at the same time, so a slow index cannot hold up or hide
        // the other one. Knaben rows are merged first, keeping its verdict when both sites list a hash.
        search_list *kl = calloc(1, sizeof *kl), *bl = calloc(1, sizeof *bl);
        bt_job job = {q, bl, 0};
        pthread_t bt_thread;
        int threaded = kl && bl && pthread_create(&bt_thread, NULL, btdig_job, &job) == 0;
        if (kl) kn_status = knaben_fetch(q, 100, kl);
        if (threaded) pthread_join(bt_thread, NULL);
        else if (bl) job.status = btdig_fetch(q, bl);
        bt_status = bl ? job.status : 0;
        if (kl) for (int i = 0; i < kl->n; i++) add_hit(list, &kl->hits[i]);
        if (bl) for (int i = 0; i < bl->n; i++) add_hit(list, &bl->hits[i]);
        free(kl);
        free(bl);
        source_word(kn_status, list->knaben, sizeof list->knaben);
        source_word(bt_status, list->btdig, sizeof list->btdig);
    }
    if(ru_started)pthread_join(ru_thread,NULL);
    if(ru.list)for(int i=0;i<ru.list->n;i++)add_hit(list,&ru.list->hits[i]);
    free(ru.list);
    shelf_filter(list,q,platform);
    int kn_ok = kn_status == 200, bt_ok = bt_status == 200;
    if (!q[0]) bt_ok = 1; // not attempted
    if (!kn_ok && !bt_ok && ru.status!=200) {
        char okn[24] = "", obt[24] = "";
        snprintf(okn, sizeof okn, "%s", list->knaben);
        snprintf(obt, sizeof obt, "%s", list->btdig);
        search_list *old = calloc(1, sizeof *old);
        long long old_at = 0;
        char oq[1024], op[16];
        if (old && load_list_file(listfile, old, oq, sizeof oq, op, sizeof op, okn, sizeof okn, obt, sizeof obt, &old_at)) {
            apply_verdicts(old, provider);
            long long now = now_s();
            response_json(out, q, platform, provider, 1, old_at, now - old_at > STALE_SECS, list->knaben, list->btdig,
                          old);
            plat_log("search: \"%.200s\" platform=%s provider=%s fresh=%d failed, using saved %lld ms knaben=%s btdig=%s hits=%d",
                     q, platform, provider[0] ? provider : "-", fresh, (long long)(plat_now_ms() - started_ms),
                     list->knaben, list->btdig, old->n);
            free(old);
            free(list);
            return 200;
        }
        plat_log("search: \"%.200s\" platform=%s provider=%s fresh=%d failed %lld ms knaben=%s/%d btdig=%s/%d",
                 q, platform, provider[0] ? provider : "-", fresh, (long long)(plat_now_ms() - started_ms),
                 list->knaben, kn_status, list->btdig, bt_status);
        free(old);
        free(list);
        sb_puts(out, "{\"ok\":false,\"error\":");
        char msg[200];
        snprintf(msg, sizeof msg, "%s did not answer",
                 !q[0] || kn_status == 0 || kn_status == 429 || kn_status >= 500 ? "Knaben" : "search sources");
        sb_json_str(out, msg);
        sb_puts(out, "}");
        return 502;
    }
    save_list_file(listfile, q, platform, list);

    // Probe missing verdicts for this provider
    if (known_provider == PROV_TORBOX) {
        char key[256];
        if (!cred_get(PROV_TORBOX, key, sizeof key)) {
            tb_probe(key, list, fresh);
            memset(key, 0, sizeof key);
        }
    } else if (known_provider == PROV_PM) {
        pm_probe(list, fresh);
    }
    apply_verdicts(list, provider);
    response_json(out, q, platform, provider, 0, list->generated_at, 0, list->knaben, list->btdig, list);
    write_atomic(lastpath, out->data ? out->data : "{}", out->len);
    plat_log("search: \"%.200s\" platform=%s provider=%s fresh=%d %lld ms knaben=%s btdig=%s hits=%d",
             q, platform, provider[0] ? provider : "-", fresh, (long long)(plat_now_ms() - started_ms),
             list->knaben, list->btdig, list->n);
    free(list);
    return 200;
}

// ---------- POST /api/search/add ----------

static void err_json(sbuf *out, int status, const char *msg) {
    sb_puts(out, "{\"ok\":false,\"error\":");
    sb_json_str(out, msg);
    sb_puts(out, "}");
    (void)status;
}

static void basename_of(const char *path, char *out, size_t len) {
    const char *slash = strrchr(path, '/');
    snprintf(out, len, "%s", slash ? slash + 1 : path);
}

static int ends_pkg(const char *name) {
    size_t n = strlen(name);
    return n >= 4 && !strcasecmp(name + n - 4, ".pkg");
}

// The folder of one of an item's files: its own folders, as in the library, or `item` when it has none
static void subdir_of(const char *path, const char *item, char *out, size_t len) {
    const char *slash = strrchr(path, '/');
    if (slash && slash > path) snprintf(out, len, "%.*s", (int)(slash - path), path);
    else snprintf(out, len, "%s", item);
}

static int tb_queue_added(const char *key, const char *id, const char *title, int cached, int install, sbuf *out,
                          char *err, size_t errlen) {
    char path[256];
    snprintf(path, sizeof path, "torrents/mylist?id=%s&bypass_cache=true", id);
    sbuf b;
    sb_init(&b);
    int status = tb_get(path, key, &b, err, errlen);
    if (status != 200 || !b.data || json_bool(json_find(b.data, "success")) != 1) {
        sb_free(&b);
        if (!err[0]) snprintf(err, errlen, "TorBox could not list the added item");
        return 502;
    }
    const char *d = json_find(b.data, "data");
    const char *item = NULL;
    if (d && *d == '{') item = d;
    else {
        for (const char *it = json_array_first(d); it; it = json_array_next(it)) {
            char iid[32];
            if (json_str_or_num(json_find(it, "id"), iid, sizeof iid) && !strcmp(iid, id)) {
                item = it;
                break;
            }
        }
    }
    if (!item) {
        sb_free(&b);
        snprintf(err, errlen, "TorBox did not list the added item");
        return 502;
    }
    long long item_id = atoll(id);
    char itemname[256] = "";
    json_string(json_find(item, "name"), itemname, sizeof itemname);
    if (!itemname[0]) snprintf(itemname, sizeof itemname, "%s", title && title[0] ? title : "download");
    sanitize_name(itemname);
    const char *files = json_find(item, "files");
    long long pkg_fid = -1;
    char pkg_name[256] = "";
    char folder[1024], subdir[512];
    dl_default_folder(folder, sizeof folder);
    long long need = 0, left = 0;
    int job_id = 0;
    char refused[300] = "";
    for (const char *f = json_array_first(files); f; f = json_array_next(f)) {
        char fname[512] = "", shortname[256] = "";
        long long fid = json_num(json_find(f, "id"), -1);
        long long fsize = json_num(json_find(f, "size"), 0);
        json_string(json_find(f, "name"), fname, sizeof fname);
        json_string(json_find(f, "short_name"), shortname, sizeof shortname);
        if (!shortname[0]) basename_of(fname, shortname, sizeof shortname);
        if (fid < 0) continue;
        if (install && pkg_fid < 0 && ends_pkg(shortname)) {
            pkg_fid = fid;
            snprintf(pkg_name, sizeof pkg_name, "%s", shortname);
        }
        if (!install) {
            char jerr[300] = "";
            subdir_of(fname, itemname, subdir, sizeof subdir);
            int jid = dl_add("torrents", item_id, fid, "", folder, subdir, shortname, fsize, &need, &left, jerr,
                             sizeof jerr);
            if (jid == -2) {
                sb_free(&b);
                snprintf(err, errlen, "%s", jerr);
                return 507;
            }
            if (jid < 0) snprintf(refused, sizeof refused, "%s", jerr); // the other files still go
            else if (!job_id) job_id = jid;
        }
    }
    sb_free(&b);
    if (install) {
        if (pkg_fid < 0) {
            snprintf(err, errlen, "No .pkg file in this torrent to install");
            return 409;
        }
        inst_source src;
        memset(&src, 0, sizeof src);
        src.link = calloc(1, 64);
        if (!src.link) {
            snprintf(err, errlen, "Out of memory.");
            return 500;
        }
        snprintf(src.kind, sizeof src.kind, "torrents");
        snprintf(src.link, 64, "%lld:%lld", item_id, pkg_fid);
        snprintf(src.name, sizeof src.name, "%s", pkg_name);
        char token[33];
        sbuf ib;
        sb_init(&ib);
        int istatus = iq_add(&src, "", token, &ib);
        free(src.link);
        if (istatus != 200) {
            char msg[300] = "";
            json_string(json_find(ib.data, "error"), msg, sizeof msg);
            sb_free(&ib);
            snprintf(err, errlen, "%s", msg[0] ? msg : "This package could not be installed.");
            return istatus == 409 ? 409 : 409;
        }
        sb_free(&ib);
        sb_printf(out, "{\"ok\":true,\"provider\":\"torbox\",\"id\":");
        sb_json_str(out, id);
        sb_puts(out, ",\"added\":true,\"queued\":true,\"install\":true,\"token\":");
        sb_json_str(out, token);
        sb_puts(out, "}");
        return 200;
    }
    if (!job_id) {
        snprintf(err, errlen, "%s", refused[0] ? refused : "TorBox does not list its files yet: look in your library");
        return 409;
    }
    sb_printf(out, "{\"ok\":true,\"provider\":\"torbox\",\"id\":");
    sb_json_str(out, id);
    sb_printf(out, ",\"added\":true,\"queued\":true,\"job_id\":%d}", job_id);
    return 200;
}

#define PM_DEPTH 12       // folders in folders
#define PM_FOLDERS_MAX 60 // folders asked for: each one is a call
typedef struct {
    int install, asked, job_id;
    char folder[1024], token[33], refused[300];
} pm_queue;

static int pm_install(pm_queue *q, const char *file_id, const char *name, char *err, size_t errlen) {
    inst_source src;
    memset(&src, 0, sizeof src);
    src.link = strdup(file_id);
    if (!src.link) {
        snprintf(err, errlen, "Out of memory.");
        return 500;
    }
    snprintf(src.kind, sizeof src.kind, "pmfile");
    snprintf(src.name, sizeof src.name, "%s", name);
    sbuf b;
    sb_init(&b);
    int status = iq_add(&src, "", q->token, &b);
    free(src.link);
    char msg[300] = "";
    if (status != 200) json_string(json_find(b.data, "error"), msg, sizeof msg);
    sb_free(&b);
    if (status == 200) return 200;
    q->token[0] = 0;
    snprintf(err, errlen, "%s", msg[0] ? msg : "This package could not be installed.");
    return 409;
}

// Queues the files of a folder in the cloud and of those in it, or installs the first package found. 200, else what to answer.
static int pm_queue_folder(pm_queue *q, const char *id, const char *subdir, int depth, char *err, size_t errlen) {
    if (depth > PM_DEPTH || q->asked >= PM_FOLDERS_MAX) {
        snprintf(q->refused, sizeof q->refused, "This item has too many folders: download it from your library");
        return 200;
    }
    q->asked++;
    sbuf b;
    sb_init(&b);
    int status = pm_list("folder", id, &b, err, errlen);
    if (status != 200) {
        sb_free(&b);
        if (!err[0]) snprintf(err, errlen, "Premiumize could not list that folder");
        return 502;
    }
    status = 200;
    for (const char *f = json_array_first(json_find(b.data, "files")); f && status == 200 && !q->token[0]; f = json_array_next(f)) {
        char fid[128] = "", name[256] = "", why[300] = "";
        json_string(json_find(f, "id"), fid, sizeof fid);
        json_string(json_find(f, "name"), name, sizeof name);
        if (!fid[0]) continue;
        if (q->install) {
            if (ends_pkg(name)) status = pm_install(q, fid, name, err, errlen);
            continue;
        }
        long long need = 0, left = 0;
        int jid = dl_add("pmfile", 0, 0, fid, q->folder, subdir, name, json_num(json_find(f, "size"), 0), &need, &left, why, sizeof why);
        if (jid == -2) {
            snprintf(err, errlen, "%s", why);
            status = 507;
        } else if (jid < 0) snprintf(q->refused, sizeof q->refused, "%s", why); // the other files still go
        else if (!q->job_id) q->job_id = jid;
    }
    for (const char *f = json_array_first(json_find(b.data, "folders")); f && status == 200 && !q->token[0]; f = json_array_next(f)) {
        char fid[128] = "", name[256] = "", below[512];
        json_string(json_find(f, "id"), fid, sizeof fid);
        json_string(json_find(f, "name"), name, sizeof name);
        sanitize_name(name);
        if (!fid[0] || !name[0]) continue;
        if (snprintf(below, sizeof below, "%s/%s", subdir, name) >= (int)sizeof below) continue;
        status = pm_queue_folder(q, fid, below, depth + 1, err, errlen);
    }
    sb_free(&b);
    return status;
}

static int pm_queue_added(const char *transfer_id, const char *title, int install, sbuf *out, char *err, size_t errlen) {
    sbuf tb;
    sb_init(&tb);
    char perr[300] = "";
    int st = pm_list("transfers", "", &tb, perr, sizeof perr);
    if (st != 200) {
        sb_free(&tb);
        snprintf(err, errlen, "%s", perr[0] ? perr : "Premiumize could not list its transfers");
        return 502;
    }
    char file_id[128] = "", folder_id[128] = "";
    for (const char *t = json_array_first(json_find(tb.data, "transfers")); t; t = json_array_next(t)) {
        char tid[128] = "";
        json_string(json_find(t, "id"), tid, sizeof tid);
        if (strcmp(tid, transfer_id)) continue;
        json_string(json_find(t, "file_id"), file_id, sizeof file_id);
        json_string(json_find(t, "folder_id"), folder_id, sizeof folder_id);
        break;
    }
    sb_free(&tb);
    if (!file_id[0] && !folder_id[0]) {
        snprintf(err, errlen, "Premiumize is still preparing this transfer: it will appear in your library when ready");
        return 409;
    }
    pm_queue q;
    memset(&q, 0, sizeof q);
    q.install = install;
    dl_default_folder(q.folder, sizeof q.folder);
    char subdir[256];
    snprintf(subdir, sizeof subdir, "%s", title && title[0] ? title : "download");
    sanitize_name(subdir);
    if (!file_id[0]) st = pm_queue_folder(&q, folder_id, subdir, 0, err, errlen);
    else if (install) st = pm_install(&q, file_id, subdir, err, errlen);
    else { // without a name: the download takes the one Premiumize has for the file
        long long need = 0, left = 0;
        q.job_id = dl_add("pmfile", 0, 0, file_id, q.folder, subdir, "", 0, &need, &left, err, errlen);
        st = q.job_id == -2 ? 507 : q.job_id < 0 ? 409 : 200;
    }
    if (st != 200) return st;
    if (install ? !q.token[0] : !q.job_id) {
        snprintf(err, errlen, "%s", q.refused[0] ? q.refused : install ? "No .pkg file in this torrent to install" : "There are no files in this torrent");
        return 409;
    }
    sb_puts(out, "{\"ok\":true,\"provider\":\"premiumize\",\"id\":");
    sb_json_str(out, transfer_id);
    sb_puts(out, ",\"added\":true,\"queued\":true");
    if (install) {
        sb_puts(out, ",\"install\":true,\"token\":");
        sb_json_str(out, q.token);
        sb_puts(out, "}");
    } else sb_printf(out, ",\"job_id\":%d}", q.job_id);
    return 200;
}

#define ADDED_TRIES 4  // an item that is added is listed with its files a moment later
#define ADDED_GAP_MS 700

// The element of a JSON array (or the one object) whose id is this one.
static const char *with_id(const char *rows, const char *id) {
    char have[128];
    if (rows && *rows == '{') return !json_str_or_num(json_find(rows, "id"), have, sizeof have) || strcmp(have, id) ? NULL : rows;
    for (const char *r = json_array_first(rows); r; r = json_array_next(r))
        if (json_str_or_num(json_find(r, "id"), have, sizeof have) && !strcmp(have, id)) return r;
    return NULL;
}

// The item that was just added, as the app's library knows it: ,"data":{TorBox's item} or ,"transfers":[{Premiumize's transfer}].
// Nothing when it is not ready to be opened yet: it is in the player's library all the same.
static void added_item(int p, const char *key, const char *id, sbuf *out) {
    const int64_t began = plat_now_ms();
    for (int attempt = 0; attempt < ADDED_TRIES; attempt++) {
        if (attempt) plat_sleep_ms(ADDED_GAP_MS);
        char err[300] = "";
        sbuf b;
        sb_init(&b);
        const char *row = NULL;
        if (p == PROV_TORBOX) {
            char path[256];
            snprintf(path, sizeof path, "torrents/mylist?id=%s&bypass_cache=true", id);
            if (tb_get(path, key, &b, err, sizeof err) == 200 && b.data) row = with_id(json_find(b.data, "data"), id);
            if (row && ((json_bool(json_find(row, "download_present")) != 1 && json_bool(json_find(row, "download_finished")) != 1) ||
                        !json_array_first(json_find(row, "files"))))
                row = NULL;
        } else if (pm_list("transfers", "", &b, err, sizeof err) == 200 && b.data) {
            char state[32] = "", file[128] = "", folder[128] = "";
            row = with_id(json_find(b.data, "transfers"), id);
            if (row) {
                json_string(json_find(row, "status"), state, sizeof state);
                json_str_or_num(json_find(row, "file_id"), file, sizeof file);
                json_str_or_num(json_find(row, "folder_id"), folder, sizeof folder);
                if ((strcmp(state, "finished") && strcmp(state, "seeding")) || (!file[0] && !folder[0])) row = NULL;
            }
        }
        const char *end = row ? json_end(row) : NULL;
        if (end) {
            sb_puts(out, p == PROV_TORBOX ? ",\"data\":" : ",\"transfers\":[");
            sb_add(out, row, (size_t)(end - row));
            if (p != PROV_TORBOX) sb_puts(out, "]");
            int files = 0;
            for (const char *f = json_array_first(json_find(row, "files")); f; f = json_array_next(f)) files++;
            if (p == PROV_TORBOX) plat_log("search: added to torbox, %d files listed after %lld ms", files, (long long)(plat_now_ms() - began));
            else plat_log("search: added to premiumize, its transfer is ready after %lld ms", (long long)(plat_now_ms() - began));
        }
        sb_free(&b);
        if (end) return;
    }
    plat_log("search: added to %s, not listed with its files after %lld ms", p == PROV_TORBOX ? "torbox" : "premiumize",
             (long long)(plat_now_ms() - began));
}

int search_add(const char *provider, const char *hash, const char *magnet, const char *name, int cached, const char *action,
               sbuf *out) {
    int p = prov_find(provider ? provider : "");
    if (p < 0) {
        err_json(out, 400, "unknown provider");
        return 400;
    }
    if (!action || !action[0]) action = "add";
    if (strcmp(action, "add") && strcmp(action, "open") && strcmp(action, "download") && strcmp(action, "install")) {
        err_json(out, 400, "action must be add, open, download or install");
        return 400;
    }
    char mag[HURL];
    if (magnet && magnet[0]) {
        snprintf(mag, sizeof mag, "%s", magnet);
    } else if (hash && valid_hash(hash)) {
        snprintf(mag, sizeof mag, "magnet:?xt=urn:btih:%s", hash);
    } else {
        err_json(out, 400, "need a magnet link or a hash");
        return 400;
    }
    char key[256];
    if (cred_get(p, key, sizeof key)) {
        err_json(out, 401, "not logged in");
        return 401;
    }
    char id[128] = "", err[300] = "", selerr[300] = "";
    int waits = 0;
    if (p == PROV_TORBOX) {
        char base[256], url[512];
        snprintf(base, sizeof base, "%s", tb_base());
        snprintf(url, sizeof url, "%s/torrents/createtorrent", base);
        char cbuf[16];
        snprintf(cbuf, sizeof cbuf, "%s", cached ? "true" : "false");
        const char *fields[6][2];
        int nf = 0;
        fields[nf][0] = "magnet", fields[nf][1] = mag, nf++;
        fields[nf][0] = "add_only_if_cached", fields[nf][1] = cbuf, nf++;
        fields[nf][0] = "details", fields[nf][1] = "false", nf++;
        if (name && name[0]) fields[nf][0] = "name", fields[nf][1] = name, nf++;
        sbuf b;
        sb_init(&b);
        char cerr[200] = "";
        int status = 0;
        const int64_t began = plat_now_ms();
        for (int attempt = 0; attempt < 2; attempt++) {
            b.len = 0;
            if (b.data) b.data[0] = 0;
            status = net_multipart(url, key, fields, nf, 20000, &b, cerr, sizeof cerr);
            if (status == 0 || status >= 500) {
                if (attempt || plat_now_ms() - began > 5000) break; // no second wait of 20 s: the app is waiting too
                plat_sleep_ms(300);
                continue;
            }
            break;
        }
        if (status == 200 && b.data && json_bool(json_find(b.data, "success")) == 1) {
            const char *d = json_find(b.data, "data");
            // one of the two: the torrent's id, or the one it has while it waits for a free place
            if (d && !json_str_or_num(json_find(d, "torrent_id"), id, sizeof id))
                waits = json_str_or_num(json_find(d, "queued_id"), id, sizeof id);
            if (!id[0]) snprintf(err, sizeof err, "TorBox did not give the item's id");
        } else {
            char detail[200] = "";
            if (b.data) json_string(json_find(b.data, "detail"), detail, sizeof detail);
            snprintf(err, sizeof err, "%s", detail[0] ? detail
                                                 : status == 0 ? "could not reach TorBox"
                                                               : status == 401 ? "TorBox refused the stored key"
                                                                               : "TorBox refused this magnet");
            status = status == 0 ? 502 : status == 401 || status == 403 ? 401 : 502;
        }
        sb_free(&b);
        if (!id[0]) {
            memset(key, 0, sizeof key);
            err_json(out, status ? status : 502, err);
            return status ? status : 502;
        }
    } else if (p == PROV_PM) {
        if (pm_search_add(mag, id, sizeof id, err, sizeof err)) {
            memset(key, 0, sizeof key);
            err_json(out, !strcmp(err, "") ? 502 : 502, err);
            return 502;
        }
    } else if (p == PROV_RD) {
        if (rd_search_add(mag, id, sizeof id, selerr, sizeof selerr, err, sizeof err)) {
            memset(key, 0, sizeof key);
            err_json(out, 502, err);
            return 502;
        }
        sb_printf(out, "{\"ok\":true,\"provider\":\"realdebrid\",\"id\":");
        sb_json_str(out, id);
        sb_puts(out, ",\"added\":true");
        if (selerr[0]) {
            sb_puts(out, ",\"select_error\":");
            sb_json_str(out, selerr);
        }
        if (strcmp(action, "add")) sb_puts(out, ",\"next\":\"library\"");
        sb_puts(out, "}");
        memset(key, 0, sizeof key);
        return 200;
    } else if (p == PROV_AD) {
        int status = ad_search_add(mag, id, sizeof id, err, sizeof err);
        if (status) {
            memset(key, 0, sizeof key);
            err_json(out, status, err);
            return status;
        }
    }
    memset(key, 0, sizeof key);
    if (!strcmp(action, "add")) {
        sb_printf(out, "{\"ok\":true,\"provider\":");
        sb_json_str(out, provider);
        sb_puts(out, ",\"id\":");
        sb_json_str(out, id);
        sb_puts(out, ",\"added\":true}");
        return 200;
    }
    int install = !strcmp(action, "install");
    if (p == PROV_RD || p == PROV_AD) { // it may still have to download there: it is queued from the library
        sb_printf(out, "{\"ok\":true,\"provider\":");
        sb_json_str(out, provider);
        sb_puts(out, ",\"id\":");
        sb_json_str(out, id);
        sb_puts(out, ",\"added\":true,\"next\":\"library\"}");
        return 200;
    }
    char key2[256];
    cred_get(p, key2, sizeof key2);
    if (!strcmp(action, "open")) { // the player chooses what to do with it, in the app
        sb_puts(out, "{\"ok\":true,\"provider\":");
        sb_json_str(out, provider);
        sb_puts(out, ",\"id\":");
        sb_json_str(out, id);
        sb_puts(out, ",\"added\":true");
        if (!waits) added_item(p, key2, id, out);
        sb_puts(out, "}");
        memset(key2, 0, sizeof key2);
        return 200;
    }
    int status;
    if (waits) {
        status = 409;
        snprintf(err, sizeof err, "TorBox starts it when you have a free slot. You will find it in your library then.");
    } else if (p == PROV_TORBOX) status = tb_queue_added(key2, id, name, cached, install, out, err, sizeof err);
    else status = pm_queue_added(id, name, install, out, err, sizeof err);
    memset(key2, 0, sizeof key2);
    if (status != 200) {
        sbuf tmp;
        sb_init(&tmp);
        sb_printf(&tmp, "{\"ok\":false,\"added\":true,\"provider\":");
        sb_json_str(&tmp, provider);
        sb_puts(&tmp, ",\"id\":");
        sb_json_str(&tmp, id);
        sb_puts(&tmp, ",\"error\":");
        sb_json_str(&tmp, err[0] ? err : "It is in your library, but it was not queued.");
        sb_puts(&tmp, "}");
        sb_free(out);
        sb_add(out, tmp.data ? tmp.data : "", tmp.len);
        sb_free(&tmp);
        return status == 507 ? 507 : 409;
    }
    return 200;
}
