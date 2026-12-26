// The account behind each stored key: who the user is, and whether the service still accepts the key.
//
// GET /api/status must answer at once, also while a service does not: it says what is known here, and a thread for each service
// asks what is not. A service that rejects the stored key itself is remembered as "refused" until it accepts one again; a server
// that does not answer, a locked account or a missing subscription is not that, and keeps the service's own message.
#include "app.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int gen;            // the key that counts: grows when it changes or goes, so an answer about an older one is dropped
    int looking;        // the service is being asked, for this gen
    int refused;        // it rejected the stored key itself
    int64_t tried_ms;   // when it was asked last without an account to show for it, 0 = not yet
    char user[1024];    // the account as JSON, "" = not known
    char error[300];    // why not
} account;

static account g_acc[PROV_COUNT]; // under g_lock
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static int retry_ms(void) {
#ifndef __PROSPERO__
    const char *env = getenv("DEBRID_ACCOUNT_RETRY_MS"); // host tests
    if (env && atoi(env) > 0) return atoi(env);
#endif
    return 30000;
}

// 1 valid (user gets the account), 0 the key itself was rejected, -1 it could not be said
static int ask(int p, const char *key, sbuf *user, char *err, size_t errlen) {
    switch (p) {
    case PROV_TORBOX: return tb_check_key(key, user, err, errlen);
    case PROV_RD: return rd_check_key(key, user, err, errlen);
    case PROV_PM: return pm_check_key(key, user, err, errlen);
    case PROV_AD: return ad_check_key(key, user, err, errlen);
    }
    return -1;
}

static void *look(void *arg) { // arg: the provider and the gen it asks for
    int p = (int)((intptr_t)arg & 15), gen = (int)((intptr_t)arg >> 4);
    char key[256] = "", err[300] = "";
    sbuf u;
    sb_init(&u);
    int rc = cred_get(p, key, sizeof key) ? -1 : ask(p, key, &u, err, sizeof err);
    memset(key, 0, sizeof key);
    if (rc != 1 && !err[0]) snprintf(err, sizeof err, "%s %s", providers[p].title, rc ? "gave no account" : "refused the key");
    pthread_mutex_lock(&g_lock);
    account *a = &g_acc[p];
    if (a->gen == gen) {
        a->looking = 0;
        a->tried_ms = rc == 1 ? 0 : plat_now_ms();
        if (rc == 1) snprintf(a->user, sizeof a->user, "%s", u.data ? u.data : "{}");
        if (rc >= 0) a->refused = !rc;
        snprintf(a->error, sizeof a->error, "%s", rc == 1 ? "" : err);
    }
    pthread_mutex_unlock(&g_lock);
    sb_free(&u);
    return NULL;
}

void accounts_look(void) {
    for (int p = 0; p < PROV_COUNT; p++) {
        char key[256];
        int stored = cred_get(p, key, sizeof key) == 0;
        memset(key, 0, sizeof key);
        if (!stored) continue;
        pthread_mutex_lock(&g_lock);
        account *a = &g_acc[p];
        int due = !a->looking && (!a->user[0] || a->refused) && (!a->tried_ms || plat_now_ms() - a->tried_ms >= retry_ms());
        int gen = a->gen;
        if (due) a->looking = 1;
        pthread_mutex_unlock(&g_lock);
        if (due && plat_start_thread(look, (void *)(intptr_t)((intptr_t)gen << 4 | p))) {
            pthread_mutex_lock(&g_lock);
            if (a->gen == gen) a->looking = 0, a->tried_ms = plat_now_ms();
            pthread_mutex_unlock(&g_lock);
        }
    }
}

void accounts_refused(int p, const char *key) {
    char stored[256] = "";
    pthread_mutex_lock(&g_lock); // held while the stored key is read: accounts_forget() comes after a new one is stored
    account *a = &g_acc[p];
    if (key && !cred_get(p, stored, sizeof stored) && !strcmp(stored, key) && !a->refused) {
        a->refused = 1;
        a->tried_ms = plat_now_ms();
        plat_log("%s no longer accepts the stored sign-in", providers[p].title);
    }
    pthread_mutex_unlock(&g_lock);
    memset(stored, 0, sizeof stored);
}

void accounts_forget(int p) {
    pthread_mutex_lock(&g_lock);
    account *a = &g_acc[p];
    int gen = a->gen >= 1 << 24 ? 1 : a->gen + 1;
    memset(a, 0, sizeof *a);
    a->gen = gen;
    pthread_mutex_unlock(&g_lock);
    if (p == PROV_AD) ad_forget(); // its lists
}

void accounts_json(int p, sbuf *out) {
    char key[256];
    int stored = cred_get(p, key, sizeof key) == 0;
    memset(key, 0, sizeof key);
    pthread_mutex_lock(&g_lock);
    account a = g_acc[p];
    pthread_mutex_unlock(&g_lock);
    sb_printf(out, "\"logged_in\":%s,\"user\":%s,\"refused\":%s,\"user_error\":", stored ? "true" : "false", stored && a.user[0] ? a.user : "null",
              stored && a.refused ? "true" : "false");
    sb_json_str(out, stored ? a.error : "");
}
