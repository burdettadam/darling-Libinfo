/* SPDX-License-Identifier: APSL-2.0
 * Actual module lookup body with injected formatting failures.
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

typedef struct { const char *name; unsigned ready; } si_mod_t;

static si_mod_t **module_list;
static uint32_t module_count;
static pthread_mutex_t module_mutex = PTHREAD_MUTEX_INITIALIZER;
static atomic_uint plugin_calls;
static int path_error, poison_path_output;
static char failed_path_output[] = "unused failure output";
static char *allocated_path;
static unsigned path_allocations, path_frees, failed_path_uses;

/* Preserve the native must-check declaration on hosts whose stdio.h does
 * not enable it. Failure output is deliberately not an allocated string.
 * These calls and their counters are protected by the actual module mutex.
 */
static int path_asprintf(char **path, const char *format, ...)
    __attribute__((format(printf, 2, 3), warn_unused_result));
static int path_asprintf(char **path, const char *format, ...) {
    if (path_error) {
        *path = poison_path_output ? failed_path_output : NULL;
        errno = path_error;
        return -1;
    }
    va_list arguments;
    va_start(arguments, format);
    int result = vasprintf(path, format, arguments);
    va_end(arguments);
    if (result >= 0) {
        if (allocated_path || !*path) abort();
        allocated_path = *path;
        ++path_allocations;
    }
    return result;
}

static void path_free(void *path) {
    if (path == failed_path_output) {
        ++failed_path_uses;
        return;
    }
    if (path && path == allocated_path) {
        ++path_frees;
        allocated_path = NULL;
    }
    free(path);
}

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
    if (path == failed_path_output) {
        ++failed_path_uses;
        atomic_fetch_add(&plugin_calls, 1);
        errno = EINVAL;
        return NULL;
    }
    if (!strstr(path, name)) abort();
    atomic_fetch_add(&plugin_calls, 1);
    errno = ENOENT;
    return NULL;
}

#define asprintf path_asprintf
#define free path_free
#include "publication.inc"
#undef free
#undef asprintf


static si_mod_t *si_module_static_search(void) { return NULL; }
static si_mod_t *si_module_static_file(void) { return NULL; }
static si_mod_t *si_module_static_cache(void) { return NULL; }
static si_mod_t *si_module_static_ds(void) { return NULL; }
static si_mod_t *si_module_static_darling(void) { return NULL; }
static int path_failure_control(const char *name, int error, int poison) {
    path_error = error;
    poison_path_output = poison;
    errno = 0;
    si_mod_t *module = si_module_with_name("cold-plugin");
    int observed_error = errno;
    unsigned failed = module != NULL || observed_error != error;
    failed += atomic_load(&plugin_calls) != 0 || failed_path_uses != 0;
    failed += path_allocations != 0 || path_frees != 0 || allocated_path != NULL;
    failed += module_list != NULL || module_count != 0;
    int lock_status = pthread_mutex_trylock(&module_mutex);
    failed += lock_status != 0;
    if (!lock_status) pthread_mutex_unlock(&module_mutex);

    /* The failure must release the lock, and a later normal allocation must
     * reach the existing loader fallback and release its successful output.
     */
    if (!lock_status) {
        path_error = 0;
        errno = 0;
        module = si_module_with_name("cold-plugin");
        observed_error = errno;
        failed += module != NULL || observed_error != ENOENT;
        failed += atomic_load(&plugin_calls) != 1 || failed_path_uses != 0;
        failed += path_allocations != 1 || path_frees != 1 || allocated_path != NULL;
        failed += module_list != NULL || module_count != 0;
        lock_status = pthread_mutex_trylock(&module_mutex);
        failed += lock_status != 0;
        if (!lock_status) pthread_mutex_unlock(&module_mutex);
    }
    printf("%s: %s; failure errno preserved, no failed-output use, retry frees its path\n",
        failed ? "FAIL" : "PASS", name);
    return failed ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    alarm(12);
    if (!strcmp(argv[1], "path-allocation"))
        return path_failure_control(argv[1], ENOMEM, 0);
    if (!strcmp(argv[1], "path-error"))
        return path_failure_control(argv[1], EOVERFLOW, 1);
    return 2;
}
