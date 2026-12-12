# Cold provider publication and optional-cache construction

This increment corrects two initialization defects in the existing Libinfo
layer. Apple's public [passwd][passwd] and [group][group] contracts describe
thread-safe lookup routines and separate caller storage for the reentrant
variants. The controls below exercise the actual selected source bodies; they
do not qualify the full Darling guest implementation.

## Publication and failure ownership

`si_search`, `si_search_file` and `si_module_with_name` used unsynchronized
static pointer caches. The built-in factories already own `dispatch_once`
tokens: search, cache, file, Directory Service, muser, mDNS and Darling's
resolver. The corrected getters call those factories on every lookup and the
built-in table is immutable. Each factory's existing once operation publishes
its state; no second pointer cache or new outer lock is needed.

Search initialization recursively discovers cache, directory, resolver and
file providers. Running these factories under the existing nonrecursive
`module_mutex` would deadlock that dependency. The dynamic-plugin path retains
its existing lock and fallback behavior. A built-in factory returning `NULL`
still reaches that fallback; the correction neither adds retries to a factory's
own once token nor converts a failed search provider into a successful one.

The dynamic fallback also checks the return value of `asprintf` before using
its output. A negative return releases `module_mutex` and preserves the
formatter's error without entering the module-loading hook or freeing an
unspecified failure output. The existing defensive null-output check remains,
and a successfully allocated path is still freed after the loading attempt.
Apple's [formatted-output contract][asprintf-apple] describes negative returns
on errors and a null output on allocation failure; the native
[asprintf contract][asprintf-native] does not guarantee a usable output after a
negative return. This follow-up changes no built-in factory or once token.

Cache construction previously initialized each category's one mutex
`CACHE_MAX` times: 360 calls for 18 distinct objects. The [POSIX mutex
contract][mutex] does not permit repeated initialization of a live mutex.
Construction now initializes each distinct mutex once and publishes
`si.private` only after all initializations succeed. On failure it destroys
only the successfully initialized prefix and frees the incomplete cache.
Allocation failure also frees any allocated name and leaves the name null.
On mutex failure the name remains owned by the static module descriptor.

The cache factory keeps returning its static descriptor after failure, with
`private == NULL`. Its existing fetch paths then return a miss and insertion
paths return without mutation. This preserves provider identity and normal
search fallback. Returning `NULL` from the cache factory would interact with
search-list compaction and its first-entry cache selection, so this correction
does not introduce that behavior. As before, the provider owns one permanent
once token; a failed optional cache stays disabled for that process, without
reinitialization or exposing partially constructed mutexes. This affects cache
availability, not account-provider or authentication policy.

## Native controls and prerequisites

From this component directory:

```sh
CC_FOR_BUILD=cc python3 tests/cold-initialization.py --thread-sanitize
ASAN_OPTIONS=detect_leaks=0 CC_FOR_BUILD=cc python3 tests/cold-initialization.py --sanitize
python3 tests/reentrant-storage.py
```

CTest registers `libinfo_cold_initialization` with ThreadSanitizer enabled and
a 60-second outer timeout. The native compiler is `CC_FOR_BUILD`, defaulting to
`cc`, independently of the compiler used for the Darwin source build. The
driver prints the selected compiler's version. It requires working native
pthread and sanitizer runtimes; missing compiler/runtime, sanitizer reports,
crashes and timeouts are failures, never skipped controls. Each child has a
12-second alarm and a 15-second parent limit. The test makes no global ASLR,
ptrace or kernel-policy change. `-no-pie` applies only to its temporary native
ThreadSanitizer executable.

The integration workflow uses an amd64 Ubuntu 26.04 runner and installs the
repository's `gcc-multilib` build dependency. Ubuntu's package metadata lists
[GCC as a dependency of gcc-multilib][gcc-multilib],
[libgcc-15-dev as a dependency of native GCC 15][gcc-native], and
[libtsan2 as a dependency of libgcc-15-dev][gcc-runtime]. These are required
dependencies, so `--no-install-recommends` does not omit GCC's ThreadSanitizer
runtime. An explicit `CC_FOR_BUILD` override must supply its own compatible
runtime; the driver does not silently switch compiler or disable sanitization.
The complete runner execution still has to establish that its selected native
toolchain can execute these controls.

`cold-initialization.py` extracts `si_module_with_name`, both search getters,
the four public reentrant account entry bodies and both copy helpers from the
selected component source. Native provider stand-ins own real `pthread_once`
tokens, fixed records and the same recursive discovery shape. Sixteen callers
start at a barrier with no warm-up and each performs 32 rounds through all four
actual `_r` entry bodies with separate records and buffers. A separate process
tests a failed search initializer and the unchanged dynamic fallback. The
provider stand-ins do not implement or qualify actual Directory Service,
resolver, file-provider or guest dispatch behavior.

Two additional fresh-process cases inject `ENOMEM` with null output and
`EOVERFLOW` with a nonallocated failure-output sentinel. They require the
original error, no use or free of that failed output, no loader-hook call or
module-list mutation, and a released mutex. Each then retries normal formatting
and checks that the existing failed-loader fallback releases its allocated
path. The formatting adapter retains `warn_unused_result` even when the host's
stdio declarations omit it. Normal formatting uses native `vasprintf`; path
allocation and free counts also cover all 512 concurrent fallback calls.

The cache control extracts the unmodified production initializer, its actual
cache structures, and the actual fetch/insert bodies. The Blocks and no-Blocks
production wrappers both invoke that shared initializer, and the extractor
checks those bindings. A native `pthread_once` adapter replaces the platform
once wrapper; it does not qualify the PowerPC once primitive or guest ABI.
It records the
addresses passed to real mutex initialization and destruction and injects
allocation/name/mutex failures. A repeated initialization is recorded and
returns `EBUSY` without executing undefined repeated initialization. Disabled
fetch/insert calls must return before accessing incomplete storage or invoking
item/list callbacks. Successful mutexes are locked and unlocked after all
callers join. Repeated access after failure must leave the same disabled state.
No test-only interface is added to the product and no host account data is read.

## Historical initialization comparison

The pre-correction production source was
`a13e682ac4ea66347ed3c75ca1e71496756fcef6`, which already contains the separately
validated reentrant storage correction. The comparison below used the eight-case
fixture recorded at `275ece46d597351456ab4bf400b20ef5d3737518`. The current fixture
also requires the fallback's formatting return to be checked, so it rejects
either older source at compilation before running these historical controls.

From this component directory, stage that original fixture and the
pre-correction source in a temporary directory without moving the checkout:

```sh
libinfo_history=$(mktemp -d)
mkdir -p "$libinfo_history/tests" "$libinfo_history/lookup.subproj"
for fixture in cold-initialization.py cold-publication.c cache-initialization.c; do
    git show "275ece46d597351456ab4bf400b20ef5d3737518:tests/$fixture" > "$libinfo_history/tests/$fixture"
done
git show 275ece46d597351456ab4bf400b20ef5d3737518:lookup.subproj/reentrant-storage.h > "$libinfo_history/lookup.subproj/reentrant-storage.h"
for source in libinfo.c si_module.c cache_module.c; do
    git show "a13e682ac4ea66347ed3c75ca1e71496756fcef6:lookup.subproj/$source" > "$libinfo_history/lookup.subproj/$source"
done
CC_FOR_BUILD=cc python3 "$libinfo_history/tests/cold-initialization.py" --thread-sanitize
```

The final command is expected to fail. Keep `libinfo_history` for the stricter
header comparison below, or remove that temporary directory after reviewing the
results. A toolchain that requires checking `asprintf` may reject this historical
source before the runtime cases; that compiler failure must not be suppressed.

The observed local comparison used x86_64
Linux and `cc (Debian 14.2.0-19) 14.2.0`, with native pthread and GCC's sanitizer
runtime. The compiler flags include `-std=gnu11 -g -O1 -Wall -Wextra -Werror
-pthread`, plus the requested sanitizer. This is not a report from the Ubuntu
integration runner.

| Fresh-process case | Actual baseline result | Corrected result |
|---|---|---|
| `cold-publication/accounts` | ThreadSanitizer reports read/write and write/write races in the actual search getters and module pointer cache; exit 66 | 16 cold callers, each provider initialized once; no sanitizer report; exit 0 |
| `cold-publication/search-failure` | ThreadSanitizer reports pointer-cache races; exit 66 | One initializer invocation per provider, 512 preserved dynamic fallback calls; exit 0 |
| `cache-initialization/success` | 360 initialization calls, 18 distinct objects, 342 duplicates; exit 1 | 18 calls, 18 objects, zero duplicates; exit 0 |
| `cache-initialization/calloc` | Invalid mutex access after the cache allocation fails; sanitizer fatal signal, exit 66 | No mutex call or allocation retained; disabled fetch/insert paths return safely; exit 0 |
| `cache-initialization/name` | 360 calls and 342 duplicates despite name allocation failure; exit 1 | No mutex call or allocation retained; disabled paths return safely; exit 0 |
| `cache-initialization/mutex-0` | 360 calls, 342 duplicates, no rollback; exit 1 | One attempted initialization, zero destructions; exit 0 |
| `cache-initialization/mutex-8` | 360 calls, 342 duplicates, no rollback; exit 1 | Nine attempts, exactly eight successful predecessors destroyed; exit 0 |
| `cache-initialization/mutex-17` | 360 calls, 342 duplicates, no rollback; exit 1 | Eighteen attempts, exactly seventeen successful predecessors destroyed; exit 0 |

That baseline failed all eight cases. The initialization correction passed all eight
under ThreadSanitizer and AddressSanitizer/UndefinedBehaviorSanitizer, and the
existing storage control still passes 4,196 checks. Leak detection was disabled
only for the recorded AddressSanitizer invocation because the development
executor does not support it; allocation/rollback counts remain explicit in
the controls. There is no sanitizer suppression list.

## Dynamic-fallback follow-up

The [tenth integration run][tenth-run] built and installed the full source but
failed `libinfo_cold_initialization` while compiling its native fixture with
Ubuntu GCC 15.2.0. The unchecked `asprintf` call in
`275ece46d597351456ab4bf400b20ef5d3737518` triggered
`-Werror=unused-result`. No runtime case from that fixture executed in that run.

The local reproduction used GCC 14.2.0 with the actual Ubuntu
`libc6-dev_2.43-2ubuntu2.7_amd64.deb` headers and `-D_FORTIFY_SOURCE=3`, which
enables their must-check declaration. The package SHA-256 was
`338a4f0c8fc38f1002447096c62cb412cfa3a5eab034857aec33e343d429551d`.
The original eight-case fixture failed with the same diagnostic against the
original source, then compiled and passed all eight under ThreadSanitizer
against the repaired source. This is a native header/compiler reproduction,
not another Ubuntu runner execution.

To reproduce that stricter-header comparison, keep the staged eight-case
fixture above and set `LIBINFO_HEADER_DEB` to the path of the verified
`libc6-dev_2.43-2ubuntu2.7_amd64.deb` archive. Extract it only into temporary
storage and create a compiler wrapper:

```sh
libinfo_headers=$(mktemp -d)
: "${LIBINFO_HEADER_DEB:?Set LIBINFO_HEADER_DEB to the verified libc6-dev archive}"
dpkg-deb -x "$LIBINFO_HEADER_DEB" "$libinfo_headers"
export LIBINFO_UBUNTU_HEADERS="$libinfo_headers/usr/include"
cat > "$libinfo_history/cc-ubuntu-headers" <<'SH'
#!/bin/sh
exec cc -D_FORTIFY_SOURCE=3 \
    -isystem "$LIBINFO_UBUNTU_HEADERS/x86_64-linux-gnu" \
    -isystem "$LIBINFO_UBUNTU_HEADERS" "$@"
SH
chmod +x "$libinfo_history/cc-ubuntu-headers"
mkdir -p "$libinfo_history/formatter-baseline"
for source in libinfo.c si_module.c cache_module.c; do
    git show "275ece46d597351456ab4bf400b20ef5d3737518:lookup.subproj/$source" > "$libinfo_history/formatter-baseline/$source"
done
CC_FOR_BUILD="$libinfo_history/cc-ubuntu-headers" \
    python3 "$libinfo_history/tests/cold-initialization.py" --thread-sanitize \
    --source-dir "$libinfo_history/formatter-baseline"
```

That command is expected to fail with `-Werror=unused-result`. Using the same
unmodified fixture and wrapper with the repaired checkout must pass all eight:

```sh
CC_FOR_BUILD="$libinfo_history/cc-ubuntu-headers" \
    python3 "$libinfo_history/tests/cold-initialization.py" --thread-sanitize \
    --source-dir "$(pwd)/lookup.subproj"
```

Both temporary directories can be removed after reviewing the comparison; no
headers are installed and no compiler warning or sanitizer option is disabled.

The expanded fixture passes all **10 cases** normally, under ThreadSanitizer,
and under AddressSanitizer/UndefinedBehaviorSanitizer with local native headers.
It also passes all 10 under ThreadSanitizer with those Ubuntu headers and
fortification enabled. The preserved must-check declaration makes the current
fixture reject the original unchecked source with local headers too. No warning
flag or sanitizer requirement was removed; the required CTest name and timeout
are unchanged. AddressSanitizer leak detection remains disabled for the recorded
executor run, with allocation ownership checked explicitly.

The two new error controls exercise the actual module-name lookup body, with
controlled formatting errors and the existing fake module-loading hook. They
do not load a native plugin or establish a new guest account result.

A fresh complete integration candidate must still rebuild Libinfo and execute
the existing eight guest account cases plus the independently required
OpenDirectory, PAM and credential gates. Native control passes cannot establish
general Libinfo thread safety or replace that guest evidence.

## Provenance

The change uses the repository's existing APSL-2.0 Libinfo source, public API
contracts and independently written controls under the same license. It does
not use restricted Apple implementation material, external implementation
copies, private memory inspection or binary instruction analysis.

[passwd]: https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man3/getpwnam_r.3.html
[group]: https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man3/getgrnam_r.3.html
[mutex]: https://man7.org/linux/man-pages/man3/pthread_mutex_destroy.3p.html
[gcc-multilib]: https://packages.ubuntu.com/resolute/gcc-multilib
[gcc-native]: https://packages.ubuntu.com/resolute/amd64/gcc-15-x86-64-linux-gnu
[gcc-runtime]: https://packages.ubuntu.com/resolute/amd64/libgcc-15-dev
[asprintf-apple]: https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man3/asprintf.3.html
[asprintf-native]: https://man7.org/linux/man-pages/man3/asprintf.3.html
[tenth-run]: https://github.com/burdettadam/darling/actions/runs/46932242846
