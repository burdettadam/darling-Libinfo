/* SPDX-License-Identifier: APSL-2.0
 * The unmodified production cache initializer runs behind a native
 * pthread_once adapter. Mutex wrappers check object lifetime and inject errors.
 */
#define _GNU_SOURCE 1
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#define CACHE_COUNT 18
#define CACHE_MAX 20
#define THREADS 16
typedef struct { int type; } si_item_t;
typedef struct { unsigned count; si_item_t **entry; } si_list_t;
typedef struct { char *name; void *private; } si_mod_t;
#include "cache-types.inc"
static si_mod_t si;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_barrier_t start;
static unsigned initializations, init_calls, distinct, duplicates, destroyed, bad_destroy;
static pthread_mutex_t *objects[CACHE_COUNT];
static unsigned live[CACHE_COUNT];
static int fail_allocation, fail_name, fail_mutex = -1;
static void *cache_allocation, *name_allocation;

/* Disabled-cache calls must return before validation, retention or mutation.
 * These callbacks make any accidental access to incomplete state fail.
 */
static uint32_t gL1CacheEnabled = 1;
#define string_equal(a, b) (strcmp((a), (b)) == 0)
static void *cache_validate_item(cache_si_private_t *cache, int cat, int where) {
    (void)cache; (void)cat; (void)where; abort();
}
static void *cache_validate_list(cache_si_private_t *cache, int cat) {
    (void)cache; (void)cat; abort();
}
static int si_item_match(si_item_t *item, int cat, const char *name, uint32_t num, int which) {
    (void)item; (void)cat; (void)name; (void)num; (void)which; abort();
}
static void si_item_release(si_item_t *item) { (void)item; abort(); }
static si_item_t *si_item_retain(si_item_t *item) { (void)item; abort(); }
static void si_list_release(si_list_t *list) { (void)list; abort(); }
static si_list_t *si_list_retain(si_list_t *list) { (void)list; abort(); }
#include "cache-access.inc"

static void *controlled_calloc(size_t count, size_t size) {
    if (fail_allocation) return NULL;
    cache_allocation = calloc(count, size);
    return cache_allocation;
}
static char *controlled_strdup(const char *value) {
    if (fail_name) return NULL;
    name_allocation = strdup(value);
    return name_allocation;
}
static void controlled_free(void *pointer) {
    if (pointer == cache_allocation) cache_allocation = NULL;
    if (pointer == name_allocation) name_allocation = NULL;
    free(pointer);
}
static int controlled_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attributes) {
    ++init_calls;
    for (unsigned i = 0; i < distinct; ++i) {
        if (objects[i] == mutex) {
            ++duplicates;
            return EBUSY; /* Detect, do not execute an undefined repeated init. */
        }
    }
    if (distinct == CACHE_COUNT) abort();
    unsigned index = distinct++;
    objects[index] = mutex;
    if ((int)index == fail_mutex) return EAGAIN;
    int result = pthread_mutex_init(mutex, attributes);
    if (!result) live[index] = 1;
    return result;
}
static int controlled_mutex_destroy(pthread_mutex_t *mutex) {
    for (unsigned i = 0; i < distinct; ++i) {
        if (objects[i] == mutex && live[i]) {
            live[i] = 0; ++destroyed;
            return pthread_mutex_destroy(mutex);
        }
    }
    ++bad_destroy;
    return EINVAL;
}

#define calloc controlled_calloc
#define strdup controlled_strdup
#define free controlled_free
#define pthread_mutex_init controlled_mutex_init
#define pthread_mutex_destroy controlled_mutex_destroy
#include "cache-body.inc"
#undef pthread_mutex_destroy
#undef pthread_mutex_init
#undef free
#undef strdup
#undef calloc

static void initialize(void) {
    ++initializations;
    cache_initialize(&si);
}
static void *worker(void *unused) {
    (void)unused;
    pthread_barrier_wait(&start);
    pthread_once(&once, initialize);
    if (si.private && (!si.name || strcmp(si.name, "cache"))) return (void *)1;
    if (!si.private) {
        si_mod_t source = {.name = "control"};
        si_item_t item = {.type = 0};
        si_item_t *entry[] = {&item};
        si_list_t list = {.count = 1, .entry = entry};
        if (cache_fetch_item(&si, 0, "control", 0, 0) || cache_fetch_list(&si, 0)) return (void *)1;
        si_cache_add_item(&si, &source, &item);
        si_cache_add_list(&si, &source, &list);
    }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    alarm(12);
    fail_allocation = !strcmp(argv[1], "calloc");
    fail_name = !strcmp(argv[1], "name");
    if (!strncmp(argv[1], "mutex-", 6)) fail_mutex = atoi(argv[1] + 6);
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
    failed += initializations != 1 || duplicates != 0 || bad_destroy != 0;
    if (fail_allocation || fail_name) {
        failed += si.private != NULL || init_calls != 0 || destroyed != 0;
        failed += cache_allocation != NULL || name_allocation != NULL;
    } else if (fail_mutex >= 0) {
        failed += si.private != NULL || init_calls != (unsigned)fail_mutex + 1;
        failed += destroyed != (unsigned)fail_mutex || cache_allocation != NULL;
        for (unsigned i = 0; i < distinct; ++i) failed += live[i] != 0;
    } else {
        failed += si.private == NULL || init_calls != CACHE_COUNT || distinct != CACHE_COUNT || destroyed != 0;
        for (unsigned i = 0; i < distinct; ++i) {
            failed += live[i] != 1;
            if (live[i]) {
                if (pthread_mutex_lock(objects[i]) || pthread_mutex_unlock(objects[i])) abort();
            }
        }
    }
    /* Once failure is terminal for this static provider: repeated access must
     * keep the disabled cache, not reinitialize or publish partial storage.
     */
    pthread_once(&once, initialize);
    failed += initializations != 1;
    printf("%s: %s; init calls=%u distinct=%u duplicates=%u rollback=%u\n",
        failed ? "FAIL" : "PASS", argv[1], init_calls, distinct, duplicates, destroyed);
    for (unsigned i = 0; i < distinct; ++i)
        if (live[i]) pthread_mutex_destroy(objects[i]);
    free(cache_allocation);
    free(name_allocation);
    pthread_barrier_destroy(&start);
    return failed ? 1 : 0;
}
