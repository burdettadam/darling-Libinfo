/* SPDX-License-Identifier: APSL-2.0
 * Actual lookup/publication and reentrant account entry bodies. The platform
 * providers below use pthread_once and fixed records, without host accounts.
 */
#define _GNU_SOURCE 1
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <grp.h>
#include <unistd.h>
#include "reentrant-storage.h"

#define LIBINFO_EXPORT
#define DARLING 1
#define DS_AVAILABLE 1
#define SYSTEM_UID_LIMIT 500
#define PLUGIN_DIR_PATH "/unused/libinfo-control"
#define PLUGIN_BUNDLE_SUFFIX "so"
#define string_equal(a, b) (strcmp((a), (b)) == 0)
#define THREADS 16
#define ROUNDS 32

typedef struct { const char *name; unsigned ready; } si_mod_t;
typedef struct { uintptr_t alignment; } si_item_t;
struct passwd {
    char *pw_name, *pw_passwd;
    uid_t pw_uid;
    gid_t pw_gid;
    time_t pw_change;
    char *pw_class, *pw_gecos, *pw_dir, *pw_shell;
    time_t pw_expire;
};

static si_mod_t **module_list;
static uint32_t module_count;
static pthread_mutex_t module_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t search_once = PTHREAD_ONCE_INIT, file_once = PTHREAD_ONCE_INIT;
static pthread_once_t cache_once = PTHREAD_ONCE_INIT, ds_once = PTHREAD_ONCE_INIT;
static pthread_once_t resolver_once = PTHREAD_ONCE_INIT;
static si_mod_t search_module, file_module, cache_module, ds_module, resolver_module;
static unsigned initializes[5];
static atomic_uint plugin_calls;
static int search_fails;
static pthread_barrier_t start;

static si_mod_t *si_module_static_search(void);
static si_mod_t *si_module_static_file(void);
static si_mod_t *si_module_static_cache(void);
static si_mod_t *si_module_static_ds(void);
static si_mod_t *si_module_static_darling(void);
static void *reallocf(void *old, size_t size) {
    void *result = realloc(old, size);
    if (!result) free(old);
    return result;
}
static si_mod_t *si_module_with_path(const char *path, const char *name) {
    if (!strstr(path, name)) abort();
    atomic_fetch_add(&plugin_calls, 1);
    errno = ENOENT;
    return NULL;
}

#include "publication.inc"

static void init_file(void) { ++initializes[1]; file_module = (si_mod_t){"file", 1}; }
static void init_cache(void) { ++initializes[2]; cache_module = (si_mod_t){"cache", 1}; }
static void init_ds(void) { ++initializes[3]; ds_module = (si_mod_t){"ds", 1}; }
static void init_resolver(void) { ++initializes[4]; resolver_module = (si_mod_t){"darling-resolver", 1}; }
static void init_search(void) {
    ++initializes[0];
    /* Search discovers other providers from its initializer. An added outer
     * nonrecursive module lock would deadlock this same dependency shape.
     */
    const char *names[] = {"cache", "ds", "darling-resolver", "file"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        si_mod_t *module = si_module_with_name(names[i]);
        if (!module || !module->ready || strcmp(module->name, names[i])) abort();
    }
    search_module = (si_mod_t){"search", 1};
}
static si_mod_t *si_module_static_search(void) {
    pthread_once(&search_once, init_search);
    return search_fails ? NULL : &search_module;
}
static si_mod_t *si_module_static_file(void) { pthread_once(&file_once, init_file); return &file_module; }
static si_mod_t *si_module_static_cache(void) { pthread_once(&cache_once, init_cache); return &cache_module; }
static si_mod_t *si_module_static_ds(void) { pthread_once(&ds_once, init_ds); return &ds_module; }
static si_mod_t *si_module_static_darling(void) { pthread_once(&resolver_once, init_resolver); return &resolver_module; }

static si_item_t *user_record(si_mod_t *module) {
    if (!module) return NULL;
    if (!module->ready) abort();
    si_item_t *item = calloc(1, sizeof(*item) + sizeof(struct passwd));
    if (!item) abort();
    struct passwd *record = (void *)(item + 1);
    *record = (struct passwd){.pw_name = "cold-user", .pw_passwd = "*", .pw_uid = 42,
        .pw_gid = 60020, .pw_class = "", .pw_gecos = "Control", .pw_dir = "/unused", .pw_shell = "/bin/sh"};
    return item;
}
static si_item_t *group_record(si_mod_t *module) {
    static char *members[] = {"cold-user", "other-control", NULL};
    if (!module) return NULL;
    if (!module->ready) abort();
    si_item_t *item = calloc(1, sizeof(*item) + sizeof(struct group));
    if (!item) abort();
    *(struct group *)(item + 1) = (struct group){.gr_name = "cold-group", .gr_passwd = "*",
        .gr_gid = 60020, .gr_mem = members};
    return item;
}
static si_item_t *si_user_byname(si_mod_t *module, const char *name) { return !strcmp(name, "cold-user") ? user_record(module) : NULL; }
static si_item_t *si_user_byuid(si_mod_t *module, uid_t uid) { return uid == 42 ? user_record(module) : NULL; }
static si_item_t *si_group_byname(si_mod_t *module, const char *name) { return !strcmp(name, "cold-group") ? group_record(module) : NULL; }
static si_item_t *si_group_bygid(si_mod_t *module, gid_t gid) { return gid == 60020 ? group_record(module) : NULL; }
static void si_item_release(si_item_t *item) { free(item); }

/* Avoid interposing native libc functions in the sanitizer runtime. */
#define getpwnam_r tested_getpwnam_r
#define getpwuid_r tested_getpwuid_r
#define getgrnam_r tested_getgrnam_r
#define getgrgid_r tested_getgrgid_r
#include "accounts.inc"

static void *worker(void *unused) {
    (void)unused;
    int failed = 0;
    pthread_barrier_wait(&start);
    for (unsigned i = 0; i < ROUNDS; ++i) {
        if (search_fails) {
            failed |= si_search() != NULL;
            failed |= si_search_file() != &file_module;
            continue;
        }
        char name_buffer[256], uid_buffer[256], group_buffer[256], gid_buffer[256];
        struct passwd byname, byuid, *user;
        struct group bygroup, bygid, *group;
        failed |= getpwnam_r("cold-user", &byname, name_buffer, sizeof(name_buffer), &user) || user != &byname;
        failed |= getpwuid_r(42, &byuid, uid_buffer, sizeof(uid_buffer), &user) || user != &byuid;
        failed |= getgrnam_r("cold-group", &bygroup, group_buffer, sizeof(group_buffer), &group) || group != &bygroup;
        failed |= getgrgid_r(60020, &bygid, gid_buffer, sizeof(gid_buffer), &group) || group != &bygid;
        if (!failed) {
            failed |= byname.pw_uid != 42 || byuid.pw_gid != 60020 || strcmp(byname.pw_name, "cold-user");
            failed |= strcmp(byuid.pw_name, "cold-user") || bygroup.gr_gid != 60020 || bygid.gr_gid != 60020;
            failed |= strcmp(bygroup.gr_name, "cold-group") || strcmp(bygid.gr_mem[1], "other-control");
            failed |= bygroup.gr_mem[2] != NULL || byname.pw_name == byuid.pw_name;
        }
    }
    return (void *)(uintptr_t)failed;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    search_fails = !strcmp(argv[1], "search-failure");
    alarm(12);
    pthread_t threads[THREADS];
    if (pthread_barrier_init(&start, NULL, THREADS)) abort();
    for (unsigned i = 0; i < THREADS; ++i)
        if (pthread_create(&threads[i], NULL, worker, NULL)) abort();
    unsigned failed = 0;
    for (unsigned i = 0; i < THREADS; ++i) {
        void *result;
        if (pthread_join(threads[i], &result)) abort();
        failed += (uintptr_t)result != 0;
    }
    for (unsigned i = 0; i < 5; ++i) failed += initializes[i] != 1;
    failed += atomic_load(&plugin_calls) != (search_fails ? THREADS * ROUNDS : 0);
    pthread_barrier_destroy(&start);
    printf("%s: %s; %u simultaneous cold callers; each provider initialized once\n",
        failed ? "FAIL" : "PASS", argv[1], THREADS);
    return failed ? 1 : 0;
}
