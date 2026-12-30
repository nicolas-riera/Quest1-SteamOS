/* A thread's block and its copy, on made-up memory (the switch itself is arm64's: tests/test_fextls_audit.py).
 * What Android code writes in the copy goes back; what the allocator wrote in the block meanwhile stays, also in
 * the next byte; Bionic's own word stays apart. Then: threads that find an allocator at the same instant.
 */
#define _GNU_SOURCE
#include "quest1_fextls.c"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%d: %s\n", __LINE__, #c); return 1; } } while (0)
#define BEFORE 1824
#define AFTER 2080
#define TP (BEFORE / 8)

static uint64_t memory[1 + (BEFORE + AFTER) / 8 + 1];

static int block(void)
{
	uint64_t *own = memory + 1, *copy;
	struct tls_state st = { .glibc_tp = (uintptr_t)(own + TP) };
	unsigned i;

	tls_before = BEFORE;
	tls_after = AFTER;
	for (i = 0; i < sizeof memory / 8; i++)
		memory[i] = i * 0x0101010101010101u;
	own[TP - 1] = 0;

	CHECK(prepare_bionic_tls(&st) == 0);
	copy = st.copy;
	CHECK((uintptr_t)(copy + TP) == st.bionic_tp && st.bionic_tp % 4096 == st.glibc_tp % 4096);
	CHECK(copy[TP - 1] && !own[TP - 1]);
	*(char *)(uintptr_t)(copy[TP - 1] + BIONIC_AREA - 1) = 1;
	for (i = 0; i < (BEFORE + AFTER) / 8; i++)
		CHECK(copy[i] == own[i] || i == TP - 1);

	copy[0] = 11;
	copy[(BEFORE + AFTER) / 8 - 1] = 12;
	copy[TP - 100] = 13;             /* a value of the driver's */
	((char *)&copy[TP + 20])[0] = 1; /* errno, say */
	((char *)&own[TP + 20])[4] = 2;  /* and the allocator's, beside it */
	own[TP + 5] = 14;                /* the allocator's, where Android has its guard */
	copy_back(&st, own);
	CHECK(own[0] == 11 && own[(BEFORE + AFTER) / 8 - 1] == 12 && own[TP - 100] == 13 && own[TP + 5] == 14);
	CHECK(((char *)&own[TP + 20])[0] == 1 && ((char *)&own[TP + 20])[4] == 2);
	CHECK(!own[TP - 1]);
	CHECK(memory[0] == 0 && memory[sizeof memory / 8 - 1] == (sizeof memory / 8 - 1) * 0x0101010101010101u);

	/* the next call: the same copy, with all that */
	i = (unsigned)copy[TP - 1];
	own[TP + 30] = 15;
	CHECK(prepare_bionic_tls(&st) == 0 && st.copy == copy);
	CHECK(copy[TP - 100] == 13 && copy[TP + 5] == 14 && copy[TP + 30] == 15 && copy[TP + 20] == own[TP + 20]);
	CHECK((unsigned)copy[TP - 1] == i);
	release_memory(&st);
	CHECK(!st.maps);
	return 0;
}

#define CROWD 4
static int ready, go;
static int places[CROWD];
static char functions[MAX_IMPL + 1];

static void *finder(void *arg)
{
	const long i = (long)arg;

	__atomic_add_fetch(&ready, 1, __ATOMIC_ACQ_REL);
	while (!__atomic_load_n(&go, __ATOMIC_ACQUIRE))
		;
	places[i] = impl_index(impl[MALLOC], &functions[i]);
	return NULL;
}

static int allocators(void)
{
	pthread_t t[CROWD];
	long i;
	int round;

	for (round = 0; round < 500; round++) {
		memset(impl, 0, sizeof impl);
		ready = go = 0;
		for (i = 0; i < CROWD; i++)
			CHECK(pthread_create(&t[i], NULL, finder, (void *)i) == 0);
		while (__atomic_load_n(&ready, __ATOMIC_ACQUIRE) < CROWD)
			;
		__atomic_store_n(&go, 1, __ATOMIC_RELEASE);
		for (i = 0; i < CROWD; i++)
			pthread_join(t[i], NULL);
		for (i = 0; i < CROWD; i++)
			CHECK(places[i] >= 0 && impl[MALLOC][places[i]] == &functions[i]);
	}
	for (i = 0; i < MAX_IMPL; i++)
		CHECK(impl_index(impl[MALLOC], &functions[i]) >= 0);
	CHECK(impl_index(impl[MALLOC], &functions[MAX_IMPL]) == -1);
	/* threads and keys: an Android library's only */
	CHECK(kind_of("malloc", 0) == MALLOC && kind_of("memalign", 0) == MEMALIGN);
	CHECK(kind_of("pthread_create", 0) == -1 && kind_of("pthread_create", 1) == THREAD_CREATE);
	CHECK(kind_of("pthread_exit", 1) == THREAD_EXIT && kind_of("free ", 1) == -1);
	return 0;
}

int main(void)
{
	return block() || allocators();
}
