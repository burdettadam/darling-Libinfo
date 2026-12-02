/* SPDX-License-Identifier: APSL-2.0
 * Native controls compile the actual copy routines. Darwin-only passwd
 * members are represented here; this is not a substitute for guest APIs.
 */
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <grp.h>
#include "reentrant-storage.h"

struct passwd {
	char *pw_name, *pw_passwd;
	uid_t pw_uid;
	gid_t pw_gid;
	time_t pw_change;
	char *pw_class, *pw_gecos, *pw_dir, *pw_shell;
	time_t pw_expire;
};

#include "account-copy.inc"

static unsigned checks, failures;
static void check(int condition, const char *description)
{
	checks++;
	if (!condition) {
		failures++;
		fprintf(stderr, "FAIL: %s\n", description);
	}
}

static int contained(const char *base, size_t capacity, const void *pointer, size_t length)
{
	uintptr_t low = (uintptr_t)base, address = (uintptr_t)pointer;
	return pointer != NULL && address >= low && address - low <= capacity &&
		length <= capacity - (address - low);
}

static int text_equal(const char *base, size_t capacity, const char *pointer, const char *expected)
{
	size_t length = strlen(expected) + 1;
	return contained(base, capacity, pointer, length) && memcmp(pointer, expected, length) == 0;
}

static int guards(const unsigned char *storage, size_t offset, size_t capacity, size_t total)
{
	for (size_t i = 0; i < total; i++)
		if ((i < offset || i >= offset + capacity) && storage[i] != 0xa5) return 0;
	return 1;
}

static void group_cases(void)
{
	union { void *alignment; unsigned char bytes[768]; } storage;
	char *names[] = { "x", "abcd", "1234567", "12345678" };
	char *list[] = { "first", "member-with-longer-name", "third", NULL };
	char *empty[] = { NULL };
	for (size_t shift = 0; shift < __alignof__(char *); shift++) {
		for (size_t name = 0; name < sizeof(names) / sizeof(names[0]); name++) {
			for (unsigned variant = 0; variant < 3; variant++) {
				struct group in = { .gr_name = names[name], .gr_passwd = "*", .gr_gid = 60020,
					.gr_mem = variant == 0 ? list : variant == 1 ? empty : NULL }, out;
				size_t offset = 32 + shift, capacity = 512;
				char *base = (char *)storage.bytes + offset;
				memset(storage.bytes, 0xa5, sizeof(storage.bytes));
				memset(&out, 0, sizeof(out));
				int status = copy_group_r(&in, &out, base, capacity);
				check(status == 0, "group copy succeeds at every caller buffer alignment");
				check(guards(storage.bytes, offset, capacity, sizeof(storage.bytes)), "group copy preserves exterior guards");
				if (status != 0) continue;
				check(out.gr_gid == in.gr_gid && text_equal(base, capacity, out.gr_name, in.gr_name), "group identity belongs to caller storage");
				if (in.gr_mem == NULL) {
					check(out.gr_mem == NULL, "absent member list retains its representation");
					continue;
				}
				size_t count = variant == 0 ? 3 : 0;
				check((uintptr_t)out.gr_mem % __alignof__(char *) == 0, "public group member vector is aligned");
				int valid = contained(base, capacity, out.gr_mem, (count + 1) * sizeof(char *));
				check(valid, "whole group member vector fits caller storage");
				if (!valid) continue;
				for (size_t i = 0; i <= count; i++) {
					char *member;
					/* Do not dereference an unaligned baseline vector. */
					memcpy(&member, (const char *)out.gr_mem + i * sizeof(member), sizeof(member));
					check(i == count ? member == NULL : text_equal(base, capacity, member, list[i]), "member strings and terminator remain bounded");
				}

				/* Find the actual minimum with real, bounded storage. No large
				 * capacities are claimed for an allocation smaller than them.
				 */
				size_t minimum = 0;
				for (; minimum < capacity; minimum++) {
					memset(storage.bytes, 0xa5, sizeof(storage.bytes));
					status = copy_group_r(&in, &out, base, minimum);
					check(guards(storage.bytes, offset, minimum, sizeof(storage.bytes)), "every short group buffer preserves exterior guards");
					if (status == 0) break;
				}
				check(minimum > 0 && minimum < capacity, "group copy has a bounded sufficient capacity");
				if (minimum == 0 || minimum >= capacity) continue;
				memset(storage.bytes, 0xa5, sizeof(storage.bytes));
				check(copy_group_r(&in, &out, base, minimum - 1) != 0, "one byte below sufficient group capacity is rejected");
				check(guards(storage.bytes, offset, minimum - 1, sizeof(storage.bytes)), "insufficient group copy does not cross supplied capacity");
				check(copy_group_r(&in, &out, base, minimum) == 0, "exact sufficient group capacity succeeds after a short retry");
			}
		}
	}
}

static void user_cases(void)
{
	unsigned char storage[512];
	struct passwd in = { .pw_name = "record", .pw_passwd = "*", .pw_uid = 60010,
		.pw_gid = 60020, .pw_change = 7, .pw_class = "", .pw_gecos = "Public name",
		.pw_dir = "/Users/record", .pw_shell = "/bin/sh", .pw_expire = 9 }, out;
	const char *strings[] = {in.pw_name, in.pw_passwd, in.pw_class, in.pw_gecos, in.pw_dir, in.pw_shell};
	size_t expected = 0;
	for (size_t i = 0; i < sizeof(strings) / sizeof(strings[0]); i++) expected += strlen(strings[i]) + 1;
	for (size_t capacity = 0; capacity <= expected; capacity++) {
		memset(storage, 0xa5, sizeof(storage));
		int status = copy_user_r(&in, &out, (char *)storage + 33, capacity);
		check((capacity == expected) == (status == 0), "passwd copy respects exact capacity");
		check(guards(storage, 33, capacity, sizeof(storage)), "passwd copy preserves exterior guards");
	}
	check(out.pw_uid == in.pw_uid && out.pw_gid == in.pw_gid && out.pw_change == 7 && out.pw_expire == 9,
		"passwd scalar fields survive bounded copy");
	check(text_equal((char *)storage + 33, expected, out.pw_name, in.pw_name) &&
		text_equal((char *)storage + 33, expected, out.pw_shell, in.pw_shell), "passwd public strings belong to caller storage");
	memset(&in, 0, sizeof(in));
	check(copy_user_r(&in, &out, NULL, 0) == 0, "absent passwd strings need no caller bytes");
}

static void arithmetic_cases(void)
{
	size_t used = SIZE_MAX - 1, bytes = 17;
	check(si_storage_reserve(&used, SIZE_MAX, 1) == 0 && used == SIZE_MAX, "size planning accepts exact maximum without narrowing");
	check(si_storage_reserve(&used, SIZE_MAX, 1) != 0 && used == SIZE_MAX, "size planning rejects addition overflow");
	used = 4;
	check(si_storage_reserve(&used, 3, 0) != 0 && used == 4, "size planning rejects a previous excess");
	used = 0;
	check(si_storage_string(&used, SIZE_MAX, SIZE_MAX) != 0 && used == 0, "string terminator cannot overflow the size plan");
	check(si_storage_vector(SIZE_MAX / sizeof(char *), &bytes) != 0 && bytes == 17, "pointer vector multiplication and terminator overflow are rejected");
	check(si_storage_vector(0, &bytes) == 0 && bytes == sizeof(char *), "empty vector includes one terminating pointer");
	used = (size_t)INT_MAX;
	check(si_storage_reserve(&used, SIZE_MAX, 1) == 0 && used == (size_t)INT_MAX + 1, "capacity arithmetic retains size_t width");
}

int main(void)
{
	group_cases();
	user_cases();
	arithmetic_cases();
	printf("reentrant storage controls: %u checks, %u failures\n", checks, failures);
	return failures != 0;
}
