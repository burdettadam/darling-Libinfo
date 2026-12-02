# Reentrant account result storage

The passwd and group `_r` APIs use a caller-provided `char` buffer and a
`size_t` capacity. Successful results must keep their pointed-to data within
that storage. Group member vectors must also satisfy the alignment of
`char *`, even when the caller's byte buffer starts at an unaligned address.

`copy_user_r` and `copy_group_r` now retain the public capacity's width and
plan the complete storage requirement before copying. Size additions and
the terminating member-pointer multiplication are checked. Group vectors
start at a computed aligned offset; the strings follow the vector. Existing
NULL versus empty-list behavior and public error propagation are retained.

## Native controls

Run `python3 tests/reentrant-storage.py` from this component. The driver
extracts the two actual copy routines from the selected `libinfo.c` into a
temporary compilation unit; it does not implement replacement routines.
The native passwd structure supplies Darwin-specific members for this
bounded control only. Real `_r` API qualification still requires the full
Darling build and the independent guest account cases.

Controls cover every pointer-alignment offset, variable-length group names,
nonempty/empty/absent member lists, terminated vectors and bounded strings,
real short buffers at every capacity through the minimum, exact-capacity
retries, exterior guards, and numerical `size_t` limits. Arithmetic controls
do not allocate huge records or supply a falsely enlarged public buffer.
No account password contents are printed.

On the original component `7e923de22d29cc300302a2ec8b6a1c64b8a76014`, the same
source-extraction control records 56 failed alignment assertions. The corrected
copy routines record 4,196 checks with zero failures on x86_64 Linux.
Address/undefined-behavior sanitizer execution also passes; leak detection is
unavailable in the development executor and was disabled for that execution.
This does not establish guest or platform-wide thread-safety qualification.

## Provenance

The behavior follows Apple's public
[group lookup contract](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man3/getgrnam_r.3.html)
and [passwd lookup contract](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man3/getpwnam_r.3.html),
and C's storage/alignment requirements. The implementation changes existing
APSL-2.0 component code in place and adds independently written arithmetic
helpers and controls under that license. No external implementation, restricted
Apple material or binary instruction inspection was used.

At `a13e682ac4ea66347ed3c75ca1e71496756fcef6`, lazy provider publication and
cache-mutex initialization remained separate follow-ups. Their subsequent
correction and native comparison are recorded in
[COLD-INITIALIZATION.md](COLD-INITIALIZATION.md). This storage change by itself
does not claim to resolve them.
