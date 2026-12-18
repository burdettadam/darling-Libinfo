/* SPDX-License-Identifier: APSL-2.0
 * Actual lookup/publication bodies. The platform
 * providers below use pthread_once and fixed records, without host accounts.
 */
#define _GNU_SOURCE 1
#include <pthread.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#define LIBINFO_EXPORT
#define DARLING 1
#define DS_AVAILABLE 1
#define PLUGIN_DIR_PATH "/unused/libinfo-control"
#define PLUGIN_BUNDLE_SUFFIX "so"
#define string_equal(a, b) (strcmp((a), (b)) == 0)
#define THREADS 16
#define ROUNDS 32

typedef struct { const char *name; unsigned ready; } si_mod_t;

static si_mod_t **module_list;
static uint32_t module_count;
static pthread_mutex_t module_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t search_once = PTHREAD_ONCE_INIT, file_once = PTHREAD_ONCE_INIT;
static pthread_once_t cache_once = PTHREAD_ONCE_INIT, ds_once = PTHREAD_ONCE_INIT;
static pthread_once_t resolver_once = PTHREAD_ONCE_INIT;
static si_mod_t search_module, file_module, cache_module, ds_module, resolver_module;
static unsigned initializes[5];
static atomic_uint factory_calls[3];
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

/* This fixture tests publication, not the separate formatter correction. */
static int format_path(char **path, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = vasprintf(path, format, arguments);
    va_end(arguments);
    return result;
}
#define asprintf format_path
#include "publication.inc"
#undef asprintf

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
    atomic_fetch_add(&factory_calls[0], 1);
    pthread_once(&search_once, init_search);
    return search_fails ? NULL : &search_module;
}
static si_mod_t *si_module_static_file(void) { atomic_fetch_add(&factory_calls[1], 1); pthread_once(&file_once, init_file); return &file_module; }
static si_mod_t *si_module_static_cache(void) { atomic_fetch_add(&factory_calls[2], 1); pthread_once(&cache_once, init_cache); return &cache_module; }
static si_mod_t *si_module_static_ds(void) { pthread_once(&ds_once, init_ds); return &ds_module; }
static si_mod_t *si_module_static_darling(void) { pthread_once(&resolver_once, init_resolver); return &resolver_module; }


static void *worker(void *unused) {
    (void)unused;
    pthread_barrier_wait(&start);
    for (unsigned i = 0; i < ROUNDS; ++i) {
        if (si_search() != (search_fails ? NULL : &search_module) ||
            si_search_file() != &file_module ||
            si_module_with_name("cache") != &cache_module)
            return (void *)1;
    }
    return NULL;
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    alarm(12);
    search_fails = !strcmp(argv[1], "search-failure");
    pthread_t threads[THREADS];
    if (pthread_barrier_init(&start, NULL, THREADS)) abort();
    for (unsigned i = 0; i < THREADS; ++i)
        if (pthread_create(&threads[i], NULL, worker, NULL)) abort();
    unsigned failed = 0;
    for (unsigned i = 0; i < THREADS; ++i) {
        void *result;
        if (pthread_join(threads[i], &result)) abort();
        failed += result != NULL;
    }
    for (unsigned i = 0; i < 5; ++i) failed += initializes[i] != 1;
    failed += atomic_load(&plugin_calls) != (search_fails ? THREADS * ROUNDS : 0);
    /* Every lookup must synchronize through its provider factory; search's
     * recursive initialization also visits the file and cache providers. */
    failed += atomic_load(&factory_calls[0]) != THREADS * ROUNDS;
    failed += atomic_load(&factory_calls[1]) != THREADS * ROUNDS + 1;
    failed += atomic_load(&factory_calls[2]) != THREADS * ROUNDS + 1;
    pthread_barrier_destroy(&start);
    printf("%s: %s\n", argv[1], failed ? "FAIL" : "PASS");
    return failed ? 1 : 0;
}
