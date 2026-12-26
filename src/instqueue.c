// The install queue: packages that go from their link (or from a file here) into the console's own installer, one at a time.
//
// An entry is checked when it is added and again at its turn, gets a stream (stream.c) that the console pulls the package
// from, and is handed to the console by the installer helper (installer.c). It is called installed only when the console's
// own records show it (installed.c). The list is kept in install-queue.tsv, so it goes on after a restart of the service.
//
// One worker thread does everything that takes time. The events of the helper and the routes only change entries under the
// lock. The lock is never held while calling stream.c, installer.c or anything that reads files or the network.
#include "app.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_ENTRIES 64
#define KEEP_ENDED 20  // of what has ended, the newest stay on the list
#define FRESH_MS 6000  // the console's word is worth nothing after this long without a new one

// The numbers are in install-queue.tsv and in streams.tsv: they keep their meaning.
enum { S_NONE, S_STARTING, S_INSTALLING, S_INSTALLED, S_FAILED, S_STOPPED, S_WAITING, S_ASKS, S_FINISHING, S_UNCONFIRMED, S_HELD };

typedef struct {
    char token[33], kind[12], *link, name[256];
    int local, state;
    char accepted[128]; // codes the player said yes to, with a comma around each
    char error[300];
    struct { char code[24], text[300]; } q[4];
    int nq;
    char title[200], title_id[16], version[24], content_id[48];
    int pkg_kind; // PKG_*
    long long size;
    int was_installed;       // INST_*, before this install
    char cid[48];            // the content id the console gave it
    int type;                // 0 a full game, 1 DLC, 2 an update
    int64_t checked_ms;      // checked with nothing before it: no need to check again at its turn, for a while
    int asked;               // the console was asked to install it
    int64_t start_ms, end_ms, took_s;
    long long served;        // when it ended: its stream may be gone
    inst_status st;          // the console's latest word on it
    int64_t st_ms, change_ms; // when that came, and when it last said something new
    int unfinished_seen, all_seen, errors_seen;
    int done_seen;           // the console said that it has finished: without that it is never called installed
    int64_t finishing_ms, look_ms;
    int follow;              // the helper has to be told to watch it
    int ended;               // it has just ended: the worker still has to tell the others
    int may_resume;          // it ended because the console went quiet: when it pulls again, the install goes on
    int told;                // a package of the Install screen: that screen has read how it ended
    int removing, was_state, stream_removed, cancel_sent, cancel_answered; // Stop: removed once nothing of it runs
    int64_t remove_ms;
} entry;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static entry *g_q[MAX_ENTRIES]; // in the order they were added
static int g_n, g_dirty;
static int64_t g_away_ms, g_held_ms; // when the console was last away (plat_away_ms); when to look at the held ones again
static int64_t g_retry_ms, g_retry_wait, g_follow_ms; // when to try the helper again: for the next one, for the running one

static int setting(const char *name, int value) {
#ifndef __PROSPERO__
    const char *v = getenv(name); // host tests
    if (v && atoi(v) > 0) return atoi(v);
#endif
    return value;
}

// ---------- entries ----------

static entry *find_locked(const char *id) { // a token or its first 8 characters
    size_t n = strlen(id);
    for (int i = 0; n >= 8 && i < g_n; i++)
        if (!strncmp(g_q[i]->token, id, n)) return g_q[i];
    return NULL;
}

static void free_entry(entry *e) {
    if (e->link) memset(e->link, 0, strlen(e->link)), free(e->link);
    free(e);
}

static void drop_locked(entry *e) {
    for (int i = 0; i < g_n; i++)
        if (g_q[i] == e) {
            memmove(&g_q[i], &g_q[i + 1], (size_t)(g_n - i - 1) * sizeof *g_q);
            g_n--;
            break;
        }
    free_entry(e);
    g_dirty = 1;
}

static int runs(const entry *e) {
    return e->removing || e->state == S_STARTING || e->state == S_INSTALLING || e->state == S_FINISHING;
}
static int has_ended(const entry *e) {
    return !e->removing && (e->state == S_INSTALLED || e->state == S_FAILED || e->state == S_STOPPED || e->state == S_UNCONFIRMED);
}
static int needs_base(const entry *e) { return (e->pkg_kind == PKG_PATCH || e->pkg_kind == PKG_DLC) && e->title_id[0]; }

static void set_state_locked(entry *e, int state, const char *error) {
    e->state = state;
    if (error != e->error) snprintf(e->error, sizeof e->error, "%s", error ? error : "");
    g_dirty = 1;
}

static void end_locked(entry *e, int state, const char *error) {
    set_state_locked(e, state, error);
    e->end_ms = plat_now_ms();
    e->took_s = e->start_ms ? (e->end_ms - e->start_ms) / 1000 : -1;
    e->ended = 1;
    e->follow = 0;
    e->may_resume = 0;
}

int iq_base_waiting(const char *title_id) { // is the full game of this title still to come?
    int yes = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) {
        const entry *e = g_q[i];
        if (e->pkg_kind == PKG_BASE && !strcmp(e->title_id, title_id) && !e->removing &&
            (e->state == S_WAITING || e->state == S_ASKS || e->state == S_STARTING || e->state == S_INSTALLING || e->state == S_FINISHING))
            yes = 1;
    }
    pthread_mutex_unlock(&g_lock);
    return yes;
}

// ---------- the file it is kept in ----------

static void list_path(char *out, size_t len) { snprintf(out, len, "%s/install-queue.tsv", plat_app_dir()); }

static void put(FILE *f, const char *s) { // a field: no tab and no line end in it
    for (; *s; s++) fputc((unsigned char)*s < 0x20 || *s == 0x7f ? ' ' : *s, f);
    fputc('\t', f);
}

static void save(void) {
    char path[600], tmp[620];
    list_path(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    pthread_mutex_lock(&g_lock);
    if (!g_dirty) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    g_dirty = 0;
    FILE *f = fopen(tmp, "w"); // hoster links only, like queue.tsv: never a direct link of a provider
    for (int i = 0; f && i < g_n; i++) {
        const entry *e = g_q[i];
        if (e->removing) continue;
        fprintf(f, "%s\t%d\t%s\t%d\t", e->token, e->state, e->kind, e->local);
        put(f, e->accepted);
        put(f, e->title_id);
        fprintf(f, "%d\t", e->pkg_kind);
        put(f, e->version);
        put(f, e->content_id);
        fprintf(f, "%lld\t%d\t", e->size, e->was_installed);
        put(f, e->cid);
        fprintf(f, "%d\t%d\t%lld\t%lld\t", e->type, e->unfinished_seen, (long long)e->took_s, e->served);
        put(f, e->name);
        put(f, e->title);
        put(f, e->link);
        put(f, e->error);
        fputc('\n', f);
    }
    int ok = f && !ferror(f);
    if (f && fclose(f)) ok = 0;
    if (!ok || rename(tmp, path)) {
        plat_log("install queue: could not be written: %s", strerror(errno));
        unlink(tmp);
    }
    pthread_mutex_unlock(&g_lock);
}

static void load(void) {
    char path[600];
    list_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    char *line = f ? malloc(16384) : NULL;
    while (line && g_n < MAX_ENTRIES && fgets(line, 16384, f)) {
        char *v[20];
        int n = 0;
        for (char *p = line, *tab; n < 20 && (tab = strchr(p, '\t')); p = tab + 1) *tab = 0, v[n++] = p;
        if (n < 20 || strlen(v[0]) != 32) continue;
        entry *e = calloc(1, sizeof *e);
        if (!e || !(e->link = strdup(v[18]))) {
            free(e);
            break;
        }
        snprintf(e->token, sizeof e->token, "%s", v[0]);
        e->state = atoi(v[1]);
        snprintf(e->kind, sizeof e->kind, "%s", v[2]);
        e->local = atoi(v[3]);
        snprintf(e->accepted, sizeof e->accepted, "%s", v[4]);
        snprintf(e->title_id, sizeof e->title_id, "%s", v[5]);
        e->pkg_kind = atoi(v[6]);
        snprintf(e->version, sizeof e->version, "%s", v[7]);
        snprintf(e->content_id, sizeof e->content_id, "%s", v[8]);
        e->size = atoll(v[9]);
        e->was_installed = atoi(v[10]);
        snprintf(e->cid, sizeof e->cid, "%s", v[11]);
        e->type = atoi(v[12]);
        e->unfinished_seen = atoi(v[13]);
        e->took_s = atoll(v[14]);
        e->served = atoll(v[15]);
        snprintf(e->name, sizeof e->name, "%s", v[16]);
        snprintf(e->title, sizeof e->title, "%s", v[17]);
        snprintf(e->error, sizeof e->error, "%s", v[19]);
        e->told = 1; // the Install screen does not know its installs again after a restart
        const int64_t now = plat_now_ms(); // its real start is not kept: time counts from the restart
        if (e->state < S_STARTING || e->state > S_HELD) e->state = S_WAITING;
        if (e->state == S_ASKS) e->state = S_WAITING; // at its turn it is checked, and asks, again
        if (e->state == S_STARTING) { // nobody knows whether the console took it: it is not sent twice
            end_locked(e, S_FAILED, "The service restarted before the PS5 answered. If it does not appear on the PS5, try again.");
            e->may_resume = 1;
        } else if (e->state == S_INSTALLING || e->state == S_FINISHING) {
            e->start_ms = e->change_ms = e->finishing_ms = now;
            e->asked = e->follow = 1;
        }
        g_q[g_n++] = e;
    }
    if (g_n) plat_log("install queue: %d restored", g_n);
    free(line);
    if (f) fclose(f);
}

// ---------- what the helper says ----------

static void on_accepted(const char *id, const char *content_id, int type) {
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(id);
    if (e && e->asked && (e->state == S_STARTING || (e->removing && e->was_state == S_STARTING))) {
        static const int types[] = {[PKG_UNKNOWN] = 0, [PKG_BASE] = 0, [PKG_PATCH] = 2, [PKG_DLC] = 1};
        snprintf(e->cid, sizeof e->cid, "%s", content_id[0] ? content_id : e->content_id);
        e->type = content_id[0] ? type : types[e->pkg_kind];
        if (e->removing) e->was_state = S_INSTALLING;
        else {
            set_state_locked(e, S_INSTALLING, "");
            e->change_ms = plat_now_ms();
            if (!content_id[0]) e->follow = 1; // the helper has nothing to ask about yet: it follows the package's own id
        }
        plat_log("install %.8s: the PS5 took it, content id %s", id, e->cid[0] ? e->cid : "(none)");
    }
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_lock);
}

static void error_text(char *out, size_t len, unsigned code) {
    if (code == 0x80B211CD) snprintf(out, len, "The PS5 found wrong data in this package (error 80B211CD). The file is probably damaged or incomplete.");
    else snprintf(out, len, "The PS5 reported error %08X.", code);
}

static void on_refused(const char *id, unsigned code) {
    char text[200];
    if (code) error_text(text, sizeof text, code);
    else snprintf(text, sizeof text, "The PS5 did not take this package.");
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(id);
    if (e && e->removing) e->was_state = S_NONE;
    else if (e && e->state == S_STARTING) end_locked(e, S_FAILED, text);
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_lock);
    plat_log("install %.8s: refused, %08x", id, code);
}

static void on_cancelled(const char *id, unsigned code) {
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(id);
    if (e) e->cancel_answered = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_lock);
    plat_log("install %.8s: cancelled on the PS5, %08x", id, code);
}

static int all_there(const inst_status *st) { return st->total > 0 && st->downloaded >= st->total; }

// What the console says in so many words. "playable" comes long before the end for a game that can start early.
static int says_done(const inst_status *st) {
    if (st->copy_only && st->copy_percent < 100) return 0;
    return !strcmp(st->word, "completed") || (!strcmp(st->word, "playable") && all_there(st));
}
static int says_nothing(const inst_status *st) { return !st->word[0] || !strcmp(st->word, "none") || !strcmp(st->word, "unreadable"); }
static int says_error(const inst_status *st) { return !strcmp(st->word, "error"); }
static int says_unfinished(const inst_status *st) { return !says_nothing(st) && !says_done(st) && !says_error(st); }

static void on_status(const char *id, const inst_status *st) {
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(id);
    if (e && (e->state == S_INSTALLING || e->state == S_FINISHING)) {
        const int64_t now = plat_now_ms();
        if (strcmp(e->st.word, st->word)) plat_log("install %.8s: %s, %lld of %lld bytes, error %08x", id, st->word, st->downloaded, st->total, st->error);
        if (strcmp(e->st.word, st->word) || e->st.downloaded != st->downloaded || e->st.copy_percent != st->copy_percent) e->change_ms = now;
        e->st = *st;
        e->st_ms = now;
        // Until the console says that this install goes on, its words may be about the copy that was there before.
        if (says_unfinished(st) && !e->unfinished_seen) e->unfinished_seen = 1, g_dirty = 1;
        if (e->unfinished_seen && all_there(st)) e->all_seen = 1;
        e->errors_seen = says_error(st) ? e->errors_seen + 1 : 0;
    }
    pthread_mutex_unlock(&g_lock);
}

static void on_lost(int hung) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) {
        entry *e = g_q[i];
        if (e->state == S_INSTALLING || e->state == S_FINISHING) e->follow = 1;
        else if (e->removing) {
            if (e->was_state == S_STARTING) e->was_state = S_NONE;
            e->cancel_answered = 1;
        } else if (e->state == S_STARTING && e->asked) {
            end_locked(e, S_FAILED, hung ? "The PS5's installer did not answer." : "The installer helper ended before the PS5 answered. If it does not appear on the PS5, try again.");
            e->may_resume = 1;
        }
    }
    g_follow_ms = 0;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_lock);
}

// ---------- the one that runs ----------

static const char *kind_of(const entry *e, char title_id[16], const char **content_id) {
    *content_id = e->content_id[0] ? e->content_id : e->cid;
    snprintf(title_id, 16, "%s", e->title_id);
    if (e->pkg_kind == PKG_BASE || e->pkg_kind == PKG_PATCH || e->pkg_kind == PKG_DLC)
        return e->pkg_kind == PKG_BASE ? "base" : e->pkg_kind == PKG_PATCH ? "patch" : "dlc";
    *content_id = e->cid; // the package could not be read: what the console called it
    if (strlen(e->cid) > 16) snprintf(title_id, 16, "%.9s", e->cid + 7);
    return e->type == 1 ? "dlc" : e->type == 2 ? "patch" : "base";
}

// Do the console's records show it?
static int in_records(const entry *e) {
    char title_id[16], version[40] = "", source[120];
    const char *cid;
    const char *kind = kind_of(e, title_id, &cid);
    if (installed_state(title_id, kind, cid, version, sizeof version, source, sizeof source) != INST_YES) return 0;
    int v = ver_cmp(e->version, version);
    return v == 0 || (v == 2 && (!e->version[0] || e->was_installed == INST_NO));
}

static void watch(const char *token) {
    stream_view v;
    const int known = !stream_get(token, &v);
    const int64_t now = plat_now_ms();
    entry copy;
    int look = 0;
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(token);
    if (!e || e->removing || (e->state != S_INSTALLING && e->state != S_FINISHING)) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    const inst_status st = e->st;
    const int fresh = e->st_ms && now - e->st_ms < FRESH_MS;
    const int delivered = known && v.outcome == STREAM_DELIVERED;
    const int counts = e->unfinished_seen || delivered;
    const int done = fresh && ((counts && says_done(&st)) || (e->all_seen && !strcmp(st.word, "none")));
    char text[300];
    error_text(text, sizeof text, st.error);
    if (done) e->done_seen = 1;
    if (fresh && says_error(&st) && (e->unfinished_seen || e->errors_seen >= 3)) end_locked(e, S_FAILED, text);
    else if (e->state == S_INSTALLING) {
        if (done || delivered) {
            set_state_locked(e, S_FINISHING, "");
            e->finishing_ms = now;
            e->look_ms = 0;
        } else if (!known) end_locked(e, S_FAILED, "The stream of this install is gone. Try again.");
        else if (v.outcome == STREAM_HUNG_UP && !(fresh && says_unfinished(&st))) {
            end_locked(e, S_STOPPED, v.error);
            e->may_resume = 1;
        } else if (v.outcome == STREAM_STALLED && !(fresh && says_unfinished(&st) && // paused on the PS5, or busy: not for ever
                                                    now - (e->change_ms > g_away_ms ? e->change_ms : g_away_ms) < setting("DEBRID_INSTALL_PAUSED_MS", 1800000))) {
            end_locked(e, S_FAILED, fresh && st.error ? text : v.error);
            e->may_resume = 1;
        }
    }
    if (e->state == S_FINISHING && now >= e->look_ms) {
        const int busy = fresh && says_unfinished(&st); // it still unpacks: the records can be about the copy before
        int64_t since = busy && e->change_ms > e->finishing_ms ? e->change_ms : e->finishing_ms;
        if (g_away_ms > since) since = g_away_ms;
        if (now - since > setting("DEBRID_INSTALL_CONFIRM_MS", 120000))
            end_locked(e, S_UNCONFIRMED, "Sent to the PS5, but the result could not be confirmed.");
        else if (!busy && e->done_seen) look = 1, copy = *e, e->look_ms = now + 1000;
    }
    pthread_mutex_unlock(&g_lock);
    if (!look || !in_records(&copy)) return;
    pthread_mutex_lock(&g_lock);
    e = find_locked(token);
    if (e && !e->removing && e->state == S_FINISHING) end_locked(e, S_INSTALLED, "");
    pthread_mutex_unlock(&g_lock);
}

// Its game did not come: what needs it waits until the game is added again.
static void hold(const char *title_id) {
    char version[40], source[120];
    if (!title_id[0] || iq_base_waiting(title_id) ||
        installed_state(title_id, "base", "", version, sizeof version, source, sizeof source) == INST_YES) return;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) {
        entry *e = g_q[i];
        if (!e->removing && needs_base(e) && !strcmp(e->title_id, title_id) && (e->state == S_WAITING || e->state == S_ASKS)) {
            e->nq = 0;
            set_state_locked(e, S_HELD, "The base game was not installed.");
        }
    }
    pthread_mutex_unlock(&g_lock);
}

static void after_end(const char *token) {
    entry copy;
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(token);
    if (e) e->ended = 0, copy = *e, g_held_ms = 0;
    pthread_mutex_unlock(&g_lock);
    if (!e) return;
    stream_view v;
    if (!stream_get(token, &v)) {
        pthread_mutex_lock(&g_lock);
        if ((e = find_locked(token))) e->served = v.served;
        pthread_mutex_unlock(&g_lock);
        stream_end(token, copy.state, copy.error);
    }
    inst_done(token);
    plat_log("install %.8s: %s%s%s", token, iq_state_name(copy.state), copy.error[0] ? ": " : "", copy.error);
    if (copy.pkg_kind == PKG_BASE && (copy.state == S_FAILED || copy.state == S_STOPPED)) hold(copy.title_id);
}

// What waits for its game goes when that is coming after all, or was installed: here, or some other way.
static void release_held(void) {
    char ids[MAX_ENTRIES][16];
    int n = 0;
    pthread_mutex_lock(&g_lock);
    const int64_t now = plat_now_ms();
    if (now >= g_held_ms) {
        g_held_ms = now + setting("DEBRID_INSTALL_HELD_MS", 30000);
        for (int i = 0; i < g_n; i++)
            if (g_q[i]->state == S_HELD && !g_q[i]->removing) snprintf(ids[n++], sizeof ids[0], "%s", g_q[i]->title_id);
    }
    pthread_mutex_unlock(&g_lock);
    for (int k = 0; k < n; k++) {
        char version[40], source[120];
        if (!iq_base_waiting(ids[k]) && installed_state(ids[k], "base", "", version, sizeof version, source, sizeof source) != INST_YES) continue;
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < g_n; i++)
            if (g_q[i]->state == S_HELD && !g_q[i]->removing && !strcmp(g_q[i]->title_id, ids[k])) set_state_locked(g_q[i], S_WAITING, "");
        pthread_mutex_unlock(&g_lock);
    }
}

// The console went quiet, the install was given up, and now it pulls again.
static void resumed(const char *token) {
    stream_view v;
    if (stream_get(token, &v) || v.ins != S_INSTALLING) return;
    int again = 0;
    char error[300] = "";
    int state = 0;
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(token);
    if (e && has_ended(e) && !e->ended) {
        if (e->may_resume) {
            set_state_locked(e, S_INSTALLING, "");
            if (!e->cid[0]) snprintf(e->cid, sizeof e->cid, "%s", e->content_id);
            e->follow = 1, e->st_ms = 0, e->change_ms = plat_now_ms(), again = 1, g_held_ms = 0;
        } else state = e->state, snprintf(error, sizeof error, "%s", e->error);
    }
    pthread_mutex_unlock(&g_lock);
    if (again) plat_log("install %.8s: the PS5 goes on with it", token);
    else if (state) stream_end(token, state, error);
}

static void remove_step(const char *token) {
    entry copy;
    const int64_t now = plat_now_ms();
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(token);
    if (!e || !e->removing) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    copy = *e;
    // Cancelling an update or a reinstall can remove the game that is installed; one that has all its bytes just finishes.
    const int cancel = e->was_state == S_INSTALLING && !e->cancel_sent && e->pkg_kind == PKG_BASE && e->was_installed == INST_NO && e->cid[0];
    if (cancel) e->cancel_sent = 1;
    e->stream_removed = 1;
    pthread_mutex_unlock(&g_lock);
    if (!copy.stream_removed) stream_remove(token, 1); // no more bytes for it
    if (cancel) {
        if (inst_cancel(token, copy.cid)) on_cancelled(token, 0);
        return;
    }
    if (copy.was_state == S_STARTING) return; // the call has not returned: it does, or the helper is ended
    if (copy.cancel_sent && !copy.cancel_answered && now - copy.remove_ms < 8000) return;
    inst_done(token);
    pthread_mutex_lock(&g_lock);
    if ((e = find_locked(token))) drop_locked(e);
    pthread_mutex_unlock(&g_lock);
    if (copy.pkg_kind == PKG_BASE) hold(copy.title_id);
}

// The helper went, or has not been told what to watch.
static void follow_running(void) {
    char token[33] = "", cid[48], why[200];
    int type = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++)
        if (g_q[i]->follow && (g_q[i]->state == S_INSTALLING || g_q[i]->state == S_FINISHING)) {
            snprintf(token, sizeof token, "%s", g_q[i]->token);
            snprintf(cid, sizeof cid, "%s", g_q[i]->cid[0] ? g_q[i]->cid : g_q[i]->content_id);
            type = g_q[i]->type;
            if (!cid[0]) g_q[i]->follow = 0, token[0] = 0; // nothing to ask about: the stream alone says how it goes
        }
    if (plat_now_ms() < g_follow_ms) token[0] = 0;
    pthread_mutex_unlock(&g_lock);
    if (!token[0]) return;
    int rc = inst_ready(why, sizeof why) != INST_READY || inst_follow(token, cid, type);
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(token);
    if (rc) g_follow_ms = plat_now_ms() + 30000;
    else if (e) e->follow = 0;
    pthread_mutex_unlock(&g_lock);
}

// ---------- the next one ----------

static int accepted(const char *list, const char *code) {
    char want[40];
    snprintf(want, sizeof want, ",%s,", code);
    return strstr(list, want) != NULL;
}

static int unanswered(const inst_check *c, const char *list) {
    for (int i = 0; i < c->nq; i++)
        if (!accepted(list, c->q[i].code)) return 1;
    return 0;
}

static void take_check_locked(entry *e, const inst_check *c) {
    snprintf(e->title, sizeof e->title, "%s", c->meta.title_name);
    snprintf(e->title_id, sizeof e->title_id, "%s", c->meta.title_id);
    snprintf(e->version, sizeof e->version, "%s", c->meta.app_ver);
    snprintf(e->content_id, sizeof e->content_id, "%s", c->meta.content_id);
    e->pkg_kind = c->meta.kind;
    e->size = c->size;
    e->was_installed = c->was_installed;
}

// The Install screen has asked its own questions about a file that is here, and may install what we cannot read.
static void local_check(inst_check *c) {
    c->nq = 0;
    if (strcmp(c->refuse_code, "base_missing")) c->refuse_code[0] = c->refuse_text[0] = 0;
}

// ad_unlock() asks this while AllDebrid prepares the link of the entry whose turn it is: says so on the list, and goes on until
// the entry is taken off it.
static int entry_waits(void *ud) {
    const char *token = ud;
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(token);
    const int on = e && !e->removing && (e->state == S_WAITING || e->state == S_STARTING);
    if (on && strcmp(e->error, AD_PREPARING)) set_state_locked(e, e->state, AD_PREPARING);
    pthread_mutex_unlock(&g_lock);
    return on && !httpd_stopped();
}

static void start_next(void) {
    const int online = plat_net_online();
    const int64_t now = plat_now_ms();
    inst_source src;
    memset(&src, 0, sizeof src);
    char token[33] = "", list[128], why[200] = "";
    int checked = 0;
    pthread_mutex_lock(&g_lock);
    int busy = 0, waiting = 0;
    entry *next = NULL;
    for (int i = 0; i < g_n; i++) busy |= runs(g_q[i]) || g_q[i]->ended, waiting += g_q[i]->state == S_WAITING && !g_q[i]->removing;
    for (int i = 0; !busy && !next && i < g_n; i++) {
        entry *e = g_q[i];
        if (e->state != S_WAITING) continue;
        int skip = 0;
        for (int k = 0; needs_base(e) && k < g_n; k++) // its game first, also when that was added later
            if (g_q[k]->pkg_kind == PKG_BASE && !strcmp(g_q[k]->title_id, e->title_id)) {
                if (g_q[k]->state == S_WAITING) {
                    e = g_q[k];
                    break;
                }
                if (g_q[k]->state == S_ASKS) skip = 1;
            }
        if (!skip && (online || e->local)) next = e;
        else if (!skip && strcmp(e->error, "Waiting for the network.")) set_state_locked(e, S_WAITING, "Waiting for the network.");
    }
    if (next && now >= g_retry_ms) {
        snprintf(token, sizeof token, "%s", next->token);
        snprintf(src.kind, sizeof src.kind, "%s", next->kind);
        snprintf(src.name, sizeof src.name, "%s", next->name);
        snprintf(list, sizeof list, "%s", next->accepted);
        src.local = next->local;
        src.patient = 1, src.keep_on = entry_waits, src.ud = token;
        src.link = strdup(next->link);
        checked = next->checked_ms && now - next->checked_ms < 60000;
    }
    pthread_mutex_unlock(&g_lock);
    if (!token[0] || !src.link) return;

    inst_check *c = NULL;
    char err[300] = "", url[1200];
    if (inst_ready(why, sizeof why) != INST_READY) {
        pthread_mutex_lock(&g_lock);
        g_retry_wait = !g_retry_wait ? setting("DEBRID_INSTALL_RETRY_MS", 15000) : g_retry_wait < 300000 ? g_retry_wait * 2 : 600000;
        g_retry_ms = plat_now_ms() + g_retry_wait;
        for (int i = 0; i < g_n; i++)
            if (g_q[i]->state == S_WAITING && strcmp(g_q[i]->error, why)) set_state_locked(g_q[i], S_WAITING, why);
        pthread_mutex_unlock(&g_lock);
        goto out;
    }
    if (!checked) {
        c = calloc(1, sizeof *c);
        int rc = c ? instcheck_run(&src, iq_base_waiting, c, err, sizeof err) : -1;
        if (c && src.local) local_check(c);
        pthread_mutex_lock(&g_lock);
        entry *e = find_locked(token);
        int go = e && e->state == S_WAITING && !e->removing;
        if (go && rc && httpd_stopped()) set_state_locked(e, S_WAITING, ""), go = 0; // its turn comes after the restart
        else if (go && rc) end_locked(e, S_FAILED, err[0] ? err : "Out of memory."), go = 0;
        else if (go && c->refuse_code[0]) end_locked(e, S_FAILED, c->refuse_text), go = 0;
        else if (go && unanswered(c, e->accepted)) {
            take_check_locked(e, c);
            memcpy(e->q, c->q, sizeof e->q);
            e->nq = c->nq;
            set_state_locked(e, S_ASKS, "");
            go = 0;
        } else if (go) take_check_locked(e, c);
        pthread_cond_broadcast(&g_cv); // the one after it need not wait
        pthread_mutex_unlock(&g_lock);
        if (!go) goto out;
    }
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(token);
    int go = e && e->state == S_WAITING && !e->removing;
    g_retry_wait = g_retry_ms = 0;
    if (go) {
        for (int i = 0; i < g_n; i++) // what the others waited for is over
            if (g_q[i]->state == S_WAITING && g_q[i]->error[0]) set_state_locked(g_q[i], S_WAITING, "");
        set_state_locked(e, S_STARTING, "");
        e->start_ms = e->change_ms = plat_now_ms();
        e->end_ms = 0;
        e->asked = e->unfinished_seen = e->all_seen = e->errors_seen = e->done_seen = 0;
        e->st_ms = 0, e->checked_ms = 0, e->cid[0] = 0;
        memset(&e->st, 0, sizeof e->st);
        snprintf(src.name, sizeof src.name, "%s", e->name);
    }
    pthread_mutex_unlock(&g_lock);
    if (!go) goto out;
    int rc = stream_open(token, &src, url, sizeof url, err, sizeof err);
    if (!rc) save(); // before it is sent: after a restart it is never sent again
    pthread_mutex_lock(&g_lock);
    e = find_locked(token);
    if (!e || e->removing) rc = -1; // stopped meanwhile: remove_step() ends it, nothing was asked of the console
    else if (rc == STREAM_NO_PLACE) {
        set_state_locked(e, S_WAITING, "Waiting for another stream to end.");
        e->checked_ms = plat_now_ms();
        g_retry_ms = e->checked_ms + 2000;
    } else if (rc && httpd_stopped()) set_state_locked(e, S_WAITING, "");
    else if (rc) end_locked(e, S_FAILED, err[0] ? err : "Out of memory.");
    else {
        e->asked = 1;
        if (e->error[0]) set_state_locked(e, S_STARTING, "");
    }
    if (e && e->removing) e->was_state = S_NONE, e->stream_removed = 0;
    char shown[256] = "";
    if (e) snprintf(shown, sizeof shown, "%s", e->title[0] ? e->title : e->name);
    pthread_mutex_unlock(&g_lock);
    if (!rc && inst_install(token, url, shown)) { // the helper went just now, before it was asked anything
        pthread_mutex_lock(&g_lock);
        if ((e = find_locked(token))) {
            if (e->removing) e->was_state = S_NONE;
            else e->ended = e->asked = 0, set_state_locked(e, S_WAITING, "");
        }
        pthread_mutex_unlock(&g_lock);
    }
out:
    memset(src.link, 0, strlen(src.link));
    free(src.link);
    free(c);
}

static void forget_oldest(void) {
    char token[33] = "";
    pthread_mutex_lock(&g_lock);
    int n = 0;
    for (int i = g_n - 1; i >= 0; i--)
        if (has_ended(g_q[i]) && !g_q[i]->ended && ++n > KEEP_ENDED) snprintf(token, sizeof token, "%s", g_q[i]->token);
    pthread_mutex_unlock(&g_lock);
    if (token[0]) iq_remove(token, 0);
}

static void *worker(void *arg) {
    (void)arg;
    while (!httpd_stopped()) {
        g_away_ms = plat_away_ms();
        char tok[MAX_ENTRIES][33];
        int what[MAX_ENTRIES], n = 0, active = 0;
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < g_n; i++) {
            const entry *e = g_q[i];
            what[n] = e->removing ? 1 : e->ended ? 2 : e->state == S_INSTALLING || e->state == S_FINISHING ? 3 : has_ended(e) ? 4 : 0;
            active |= (what[n] && what[n] != 4) || e->state == S_WAITING || e->state == S_STARTING;
            if (what[n]) snprintf(tok[n++], sizeof tok[0], "%s", e->token);
        }
        pthread_mutex_unlock(&g_lock);
        for (int i = 0; i < n; i++) {
            if (what[i] == 1) remove_step(tok[i]);
            else if (what[i] == 2) after_end(tok[i]);
            else if (what[i] == 3) watch(tok[i]);
            else resumed(tok[i]);
        }
        follow_running();
        release_held();
        start_next();
        forget_oldest();
        save();
        pthread_mutex_lock(&g_lock);
        int again = 0; // something ended or may start: no waiting for it
        for (int i = 0; i < g_n; i++) again |= g_q[i]->ended;
        if (!again) {
            struct timeval tv;
            gettimeofday(&tv, NULL);
            long long us = tv.tv_usec + (active ? 250 : 2000) * 1000LL;
            struct timespec ts = {tv.tv_sec + (time_t)(us / 1000000), (long)(us % 1000000) * 1000};
            pthread_cond_timedwait(&g_cv, &g_lock, &ts);
        }
        pthread_mutex_unlock(&g_lock);
    }
    return NULL;
}

// ---------- the routes ----------

static void refusal(sbuf *out, const char *code, const char *error, int ask, const inst_check *c) {
    sb_puts(out, "{\"ok\":false,\"error\":");
    sb_json_str(out, error);
    sb_printf(out, ",\"code\":\"%s\",\"needs_confirmation\":%s,\"offer_base_first\":false,\"base_path\":\"\"", code, ask ? "true" : "false");
    if (c) {
        sb_puts(out, ",");
        instcheck_json(c, out);
    }
    sb_puts(out, "}");
}

static int plain_error(sbuf *out, int status, const char *code, const char *error) {
    refusal(out, code, error, 0, NULL);
    return status;
}

// Is this very package on the list and still to be installed? By its link, or by what its header says.
static int listed_locked(const inst_source *src, const inst_check *c) {
    for (int i = 0; i < g_n; i++) {
        const entry *e = g_q[i];
        if (has_ended(e) || e->state == S_HELD) continue;
        if (!strcmp(e->kind, src->kind) && !strcmp(e->link, src->link)) return 1;
        if (c && c->meta.content_id[0] && e->pkg_kind == c->meta.kind && !strcmp(e->content_id, c->meta.content_id) && !strcmp(e->version, c->meta.app_ver))
            return 1;
    }
    return 0;
}

int iq_add(const inst_source *src, const char *accept, char token[33], sbuf *out) {
    static const char in_list[] = "This package is already in the list.";
    char err[300] = "", why[200] = "", list[128];
    token[0] = 0;
    for (const char *p = src->link; *p; p++)
        if ((unsigned char)*p < 0x20 || *p == 0x7f) return plain_error(out, 400, "bad_link", "This is not a link.");
    snprintf(list, sizeof list, ",%s,", accept ? accept : "");
    pthread_mutex_lock(&g_lock);
    int dup = listed_locked(src, NULL);
    pthread_mutex_unlock(&g_lock);
    if (dup) return plain_error(out, 409, "in_list", in_list);
    if (inst_ready(why, sizeof why) != INST_READY) {
        char *p = src->local ? strstr(why, ", or download the file instead") : NULL; // it is here already
        if (p) snprintf(p, sizeof why - (size_t)(p - why), ".");
        return plain_error(out, 503, "no_helper", why);
    }
    entry *e = calloc(1, sizeof *e);
    inst_check *c = calloc(1, sizeof *c);
    int status = 200;
    if (!e || !c || !(e->link = strdup(src->link))) status = plain_error(out, 500, "memory", "Out of memory.");
    else if (instcheck_run(src, iq_base_waiting, c, err, sizeof err)) status = plain_error(out, 400, "link", err[0] ? err : "The link does not work.");
    else {
        if (src->local) local_check(c);
        if (c->refuse_code[0]) refusal(out, c->refuse_code, c->refuse_text, 0, c), status = 409;
        else if (unanswered(c, list)) refusal(out, c->q[0].code, c->q[0].text, 1, c), status = 409;
    }
    char old[MAX_ENTRIES][33];
    int nold = 0;
    if (status == 200) {
        snprintf(e->kind, sizeof e->kind, "%s", src->kind);
        e->local = src->local;
        stream_name(src->kind, src->link, src->name[0] ? src->name : c->name, e->name, sizeof e->name);
        snprintf(e->accepted, sizeof e->accepted, "%s", list);
        stream_token(e->token);
        e->took_s = -1;
        e->state = S_WAITING;
        take_check_locked(e, c);
        pthread_mutex_lock(&g_lock);
        int alone = 1;
        for (int i = 0; i < g_n; i++) alone &= !runs(g_q[i]) && g_q[i]->state != S_WAITING;
        if (listed_locked(src, c)) status = plain_error(out, 409, "in_list", in_list);
        else if (g_n >= MAX_ENTRIES) status = plain_error(out, 409, "full", "The list is full. Remove what is finished first.");
        else {
            for (int i = 0; i < g_n; i++) { // it takes the place of an earlier try, and wakes what waited for this game
                entry *o = g_q[i];
                if ((has_ended(o) || o->state == S_HELD) && !strcmp(o->kind, e->kind) && !strcmp(o->link, e->link)) snprintf(old[nold++], 33, "%s", o->token);
                else if (o->state == S_HELD && e->pkg_kind == PKG_BASE && !strcmp(o->title_id, e->title_id)) set_state_locked(o, S_WAITING, "");
            }
            if (alone) e->checked_ms = plat_now_ms();
            snprintf(token, 33, "%s", e->token);
            g_q[g_n++] = e;
            e = NULL;
            g_dirty = 1;
            g_retry_ms = 0;
            sb_printf(out, "{\"ok\":true,\"token\":\"%s\",\"state\":\"waiting\"}", token);
            plat_log("install %.8s: added, %s, %lld bytes", token, g_q[g_n - 1]->name, g_q[g_n - 1]->size);
            pthread_cond_broadcast(&g_cv);
        }
        pthread_mutex_unlock(&g_lock);
    }
    for (int i = 0; i < nold; i++) iq_remove(old[i], 1);
    save();
    free(c);
    if (e) free_entry(e);
    return status;
}

int iq_answer(const char *id, int go) {
    char token[33] = "";
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(id);
    if (e && e->state == S_ASKS && !e->removing) {
        snprintf(token, sizeof token, "%s", e->token);
        for (int i = 0; go && i < e->nq; i++) {
            size_t n = strlen(e->accepted);
            if (!accepted(e->accepted, e->q[i].code)) snprintf(e->accepted + n, sizeof e->accepted - n, "%s,", e->q[i].code);
        }
        if (go) e->nq = 0, set_state_locked(e, S_WAITING, "");
        pthread_cond_broadcast(&g_cv);
    }
    pthread_mutex_unlock(&g_lock);
    if (!token[0]) return -1;
    return go ? 0 : iq_remove(token, 0);
}

int iq_remove(const char *id, int force) {
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(id);
    if (!e) {
        pthread_mutex_unlock(&g_lock);
        return stream_remove(id, force);
    }
    if (runs(e)) {
        if (force && !e->removing) {
            plat_log("install %.8s: stop requested", e->token);
            e->was_state = e->state;
            e->removing = 1;
            e->remove_ms = plat_now_ms();
            set_state_locked(e, S_STOPPED, "You stopped it.");
            pthread_cond_broadcast(&g_cv);
        }
        pthread_mutex_unlock(&g_lock);
        return force ? 0 : -1;
    }
    char token[33], title_id[16] = "";
    snprintf(token, sizeof token, "%s", e->token);
    if (e->pkg_kind == PKG_BASE && !has_ended(e)) snprintf(title_id, sizeof title_id, "%s", e->title_id);
    pthread_mutex_unlock(&g_lock);
    stream_view v;
    if (!stream_get(token, &v) && stream_remove(token, force)) return -1; // the console still reads from it
    pthread_mutex_lock(&g_lock);
    if ((e = find_locked(token)) && !runs(e)) drop_locked(e);
    pthread_mutex_unlock(&g_lock);
    if (title_id[0]) hold(title_id);
    save();
    return 0;
}

void iq_clear_installed(int local) {
    for (;;) {
        char token[33] = "";
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < g_n && !token[0]; i++)
            if (g_q[i]->state == S_INSTALLED && !g_q[i]->removing && g_q[i]->local == local && (!local || g_q[i]->told)) snprintf(token, sizeof token, "%s", g_q[i]->token);
        pthread_mutex_unlock(&g_lock);
        if (!token[0] || iq_remove(token, 1)) return;
    }
}

int iq_state(const char *token, int *ins, long long *done, long long *total, char *err, size_t errlen) {
    stream_view v;
    const int known = !stream_get(token, &v);
    pthread_mutex_lock(&g_lock);
    entry *e = find_locked(token);
    if (e) {
        if (has_ended(e)) e->told = 1;
        *ins = e->state, *total = e->size;
        *done = known && !has_ended(e) ? v.served : e->served;
        snprintf(err, errlen, "%s", e->error);
    }
    pthread_mutex_unlock(&g_lock);
    return e ? 0 : -1;
}

int iq_busy(void) {
    int busy = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) busy |= runs(g_q[i]);
    pthread_mutex_unlock(&g_lock);
    return busy;
}

const char *iq_state_name(int state) {
    static const char *const names[] = {"", "starting", "installing", "installed", "failed", "stopped", "waiting", "needs_answer", "finishing", "unconfirmed", "held"};
    return state >= 0 && state < (int)(sizeof names / sizeof *names) ? names[state] : "";
}

void iq_list_json(sbuf *out) {
    pthread_mutex_lock(&g_lock);
    int n = g_n;
    entry *list = malloc((size_t)(n ? n : 1) * sizeof *list);
    for (int i = 0; list && i < n; i++) {
        list[i] = *g_q[i];
        list[i].link = NULL;
    }
    pthread_mutex_unlock(&g_lock);
    const int64_t now = plat_now_ms();
    sb_puts(out, "{\"ok\":true,\"streams\":[");
    for (int i = 0; list && i < n; i++) {
        const entry *e = &list[i];
        stream_view v;
        if (stream_get(e->token, &v)) { // it has no stream yet, or not any more
            memset(&v, 0, sizeof v);
            v.served = v.ins_done = e->served;
            v.idle_s = 0;
        }
        const int started = e->start_ms > 0;
        snprintf(v.token, sizeof v.token, "%s", e->token);
        snprintf(v.kind, sizeof v.kind, "%s", e->kind);
        snprintf(v.name, sizeof v.name, "%s", e->name);
        snprintf(v.content_id, sizeof v.content_id, "%s", e->cid[0] ? e->cid : e->content_id);
        snprintf(v.status, sizeof v.status, "%s", e->st_ms && !has_ended(e) ? e->st.word : "");
        snprintf(v.error, sizeof v.error, "%s", e->error);
        v.size = v.ins_total = e->size;
        v.ins = e->state;
        v.ins_age_s = started ? (now - e->start_ms) / 1000 : -1;
        v.ins_time_s = has_ended(e) ? e->took_s : -1;
        if (!started) v.report_age_s = -1;
        if (i) sb_puts(out, ",");
        stream_view_json(&v, out);
        sb_puts(out, ",\"title\":");
        sb_json_str(out, e->title);
        sb_puts(out, ",\"title_id\":");
        sb_json_str(out, e->title_id);
        sb_printf(out, ",\"package_kind\":\"%s\",\"questions\":[",
                  e->pkg_kind == PKG_BASE ? "base" : e->pkg_kind == PKG_PATCH ? "patch" : e->pkg_kind == PKG_DLC ? "dlc" : "");
        for (int k = 0; e->state == S_ASKS && k < e->nq; k++) {
            sb_printf(out, "%s{\"code\":\"%s\",\"text\":", k ? "," : "", e->q[k].code);
            sb_json_str(out, e->q[k].text);
            sb_puts(out, "}");
        }
        sb_puts(out, "]}");
    }
    stream_list_json(out, n == 0 || !list);
    sb_puts(out, "]}");
    free(list);
}

void iq_init(void) {
    static const inst_events ev = {on_accepted, on_refused, on_status, on_cancelled, on_lost};
    inst_init(&ev);
    load();
    for (int i = 0; i < g_n; i++) stream_adopt(g_q[i]->token);
    stream_unowned();
    plat_start_thread(worker, NULL);
}
