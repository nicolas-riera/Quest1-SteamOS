// test_wrap_list.c: every interface vrclient hands out gets a wrapper, however many SteamVR restarts there were.
// Until 2026-12-17 the 9th went out unwrapped and Steam crashed in its next spectator session (wrap_list.h).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "wrap_list.h"

static int fails;
#define CHECK(c)                                                                                                   \
	do {                                                                                                       \
		if (!(c)) {                                                                                        \
			printf("FAIL line %d: %s\n", __LINE__, #c);                                                \
			fails++;                                                                                   \
		}                                                                                                  \
	} while (0)

struct wrapper {
	const void *real;
};

static int made;

static void *make(const void *real, void *arg)
{
	(void)arg;
	struct wrapper *w = malloc(sizeof(*w));
	if (w) {
		w->real = real;
		made++;
	}
	return w;
}

static void *no_memory(size_t n)
{
	(void)n;
	return NULL;
}

int main(void)
{
	struct wrap_entry *head = NULL;
	static char reals[100]; // 100 distinct interface objects: 100 SteamVR restarts
	void *first[100];
	for (int i = 0; i < 100; i++) {
		void *w = wrap_list_get(&head, &reals[i], make, NULL, malloc);
		first[i] = w;
		CHECK(w != NULL);
		CHECK(w != &reals[i]); // never the real interface, also after the 8th (the old limit)
		CHECK(w && ((struct wrapper *)w)->real == &reals[i]);
	}
	CHECK(made == 100);
	// asked again: the same wrapper, none made
	for (int i = 0; i < 100; i++)
		CHECK(wrap_list_get(&head, &reals[i], make, NULL, malloc) == first[i]);
	CHECK(made == 100);
	// a wrapper asked through here again (a library between Steam and vrclient): itself, not wrapped twice
	for (int i = 0; i < 100; i += 9)
		CHECK(wrap_list_get(&head, first[i], make, NULL, malloc) == first[i]);
	CHECK(made == 100);
	CHECK(wrap_list_get(&head, NULL, make, NULL, malloc) == NULL);
	// out of memory: NULL, so that the caller knows nothing was made
	static char other;
	CHECK(wrap_list_get(&head, &other, make, NULL, no_memory) == NULL);

	if (fails) {
		printf("%d check(s) failed\n", fails);
		return 1;
	}
	printf("wrap_list: all checks passed\n");
	return 0;
}
