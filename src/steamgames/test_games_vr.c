// test_games_vr.c: quest1_games_vr.h against a stand-in for SteamVR's client, and quest1_games_rate.h. Exits 0 when every check passes.
// Built and run by tests/test_native.py.
#define _GNU_SOURCE
#include "quest1_games_vr.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

// ---- the rate

//! A game that draws fps[divisor] pictures a second for `seconds`; how often its rate changed
static int play(struct rate *r, double *now, double seconds, const double fps[4])
{
	int changes = 0, was = r->divisor;
	for (const double end = *now + seconds; *now < end;) {
		*now += 1 / fps[was];
		int is = rate_frame(r, *now, 71.82);
		changes += is != was;
		was = is;
	}
	return changes;
}

static int after_a_minute(double fps)
{
	struct rate r = RATE_INIT;
	double now = 0;
	play(&r, &now, 60, (const double[4]){0, fps, fps, fps});
	return r.divisor;
}

static void rates(void)
{
	CHECK(after_a_minute(71.8) == 1);
	CHECK(after_a_minute(50) == 1);
	CHECK(after_a_minute(35.9) == 2); // one step for each picture
	CHECK(after_a_minute(28) == 2);
	CHECK(after_a_minute(16) == 3);

	// Sopwith VR as measured: 10 pictures a second at 72 steps, 15.6 at 36, 16.4 at 24
	struct rate r = RATE_INIT;
	double now = 0;
	CHECK(play(&r, &now, 120, (const double[4]){0, 10, 15.6, 16.4}) == 1 && r.divisor == 3);
	// back up, one step at a time
	play(&r, &now, 40, (const double[4]){0, 70, 70, 70});
	CHECK(r.divisor == 1);
	// fast enough for the higher rate only while it has the lower one: it does not go to and fro
	r = (struct rate)RATE_INIT;
	now = 0;
	CHECK(play(&r, &now, 600, (const double[4]){0, 14, 20, 32}) <= 14);
	// a loading screen says nothing
	r = (struct rate)RATE_INIT;
	for (int i = 0; i < 20; i++)
		CHECK(rate_frame(&r, i * 3.0, 71.82) == 1);
}

// ---- the client: its older interfaces call the newer ones, as SteamVR's do

struct object {
	void **table;
};
static void *tables[4][64];
static struct object system26 = {tables[0]}, system19 = {tables[1]}, compositor29 = {tables[2]}, compositor20 = {tables[3]};

static float real_float(void *o, uint32_t device, int prop, int *error)
{
	(void)o, (void)device, (void)error;
	return prop == VR_DISPLAY_FREQUENCY ? 71.82f : 5;
}
static float old_float(void *o, uint32_t device, int prop, int *error)
{
	(void)o;
	return ((float (*)(void *, uint32_t, int, int *))system26.table[23])(&system26, device, prop, error);
}
static void real_size(void *o, uint32_t *w, uint32_t *h)
{
	(void)o;
	*w = 1496;
	*h = 1664;
}
static int real_wait(void *o, void *a, uint32_t b, void *c, uint32_t d)
{
	(void)o, (void)a, (void)b, (void)c, (void)d;
	usleep(100000);
	return 7;
}
static int old_wait(void *o, void *a, uint32_t b, void *c, uint32_t d)
{
	(void)o;
	return ((int (*)(void *, void *, uint32_t, void *, uint32_t))compositor29.table[2])(&compositor29, a, b, c, d);
}
static uint32_t waiting[8][5]; //!< events: type, device, age, process, the one before
static int events, input;
static bool real_poll(void *o, uint32_t *event, uint32_t size)
{
	(void)o, (void)size;
	if (!events)
		return false;
	memcpy(event, waiting[0], sizeof(waiting[0]));
	memmove(waiting, waiting + 1, sizeof(waiting) - sizeof(waiting[0]));
	events--;
	return true;
}
static bool old_poll(void *o, uint32_t *event, uint32_t size)
{
	(void)o;
	return ((bool (*)(void *, uint32_t *, uint32_t))system26.table[30])(&system26, event, size);
}
static bool real_input(void *o)
{
	(void)o;
	return input;
}
static void send(uint32_t type, uint32_t process)
{
	waiting[events][0] = type, waiting[events][3] = process, waiting[events][4] = 0;
	events++;
}

//! The dashboard comes and goes: as an older interface tells it, which asks the newer one through our own entry
static void focus(void)
{
	uint32_t e[16];
	bool (*poll)(void *, uint32_t *, uint32_t) = (bool (*)(void *, uint32_t *, uint32_t))tables[1][30];
	CHECK(poll != old_poll);
	send(FOCUS_CAPTURED, 7), send(FOCUS_CAPTURED, 7), send(100, 0);
	CHECK(poll(&system19, e, sizeof(e)) && e[0] == FOCUS_CAPTURED);
	CHECK(poll(&system19, e, sizeof(e)) && e[0] == 100); // the second one was left out
	CHECK(!poll(&system19, e, sizeof(e)));
	input = 1; // "released" does not come
	CHECK(!poll(&system19, e, sizeof(e)));
	usleep(1100000);
	CHECK(poll(&system19, e, sizeof(e)) && e[0] == FOCUS_RELEASED && !e[3]);
	CHECK(!poll(&system19, e, sizeof(e)));
}

static void *real_interface(void *o, const char *name, int *error)
{
	(void)o, (void)error;
	return !strcmp(name, "IVRSystem_026")       ? &system26
	       : !strcmp(name, "IVRSystem_019")     ? &system19
	       : !strcmp(name, "IVRSystem_099")     ? &system19
	       : !strcmp(name, "IVRCompositor_029") ? &compositor29
	       : !strcmp(name, "IVRCompositor_020") ? &compositor20
	                                            : NULL;
}

static void client(void)
{
	void *table[8] = {[VR_GET_INTERFACE] = (void *)real_interface};
	struct object core = {table};
	tables[0][23] = (void *)real_float;
	tables[1][23] = (void *)old_float;
	tables[1][0] = tables[0][0] = (void *)real_size;
	tables[0][30] = (void *)real_poll, tables[1][30] = (void *)old_poll;
	tables[0][42] = tables[1][39] = (void *)real_input;
	tables[2][2] = (void *)real_wait;
	tables[3][2] = (void *)old_wait;

	vr_hook_client(NULL);
	vr_hook_client(&core);
	vr_hook_client(&core); // twice changes nothing
	void *(*get)(void *, const char *, int *) = (void *(*)(void *, const char *, int *))table[VR_GET_INTERFACE];
	CHECK(get(&core, "IVRNothing_001", NULL) == NULL);
	CHECK(get(&core, "IVRSystem_099", NULL) == &system19 && tables[1][23] == (void *)old_float); // not a version that is known
	get(&core, "IVRSystem_026", NULL);
	get(&core, "IVRCompositor_029", NULL);
	get(&core, "IVRSystem_019", NULL);
	get(&core, "IVRCompositor_020", NULL);

	CHECK(tables[1][30] == (void *)old_poll); // off unless asked for
	setenv("QUEST1_VR_FOCUS", "1", 1);
	get(&core, "IVRSystem_026", NULL);
	get(&core, "IVRSystem_019", NULL);
	focus();

	uint32_t w, h;
	void (*size)(void *, uint32_t *, uint32_t *) = (void (*)(void *, uint32_t *, uint32_t *))tables[1][0];
	size(&system19, &w, &h);
	CHECK(w == 1496 && h == 1664);
	setenv("QUEST1_VR_SIZE", "1224x1360", 1);
	size(&system19, &w, &h);
	CHECK(w == 1224 && h == 1360);
	setenv("QUEST1_VR_SIZE", "2000x2000", 1); // never more than SteamVR's own
	size(&system19, &w, &h);
	CHECK(w == 1496 && h == 1664);

	float (*rate)(void *, uint32_t, int, int *) = (float (*)(void *, uint32_t, int, int *))tables[1][23];
	int (*wait)(void *, void *, uint32_t, void *, uint32_t) = (int (*)(void *, void *, uint32_t, void *, uint32_t))tables[3][2];
	CHECK(rate(&system19, 0, 1000, NULL) == 5);
	CHECK(rate(&system19, 0, VR_DISPLAY_FREQUENCY, NULL) == 71.82f);
	for (int i = 0; i < 25; i++) // ten pictures a second
		CHECK(wait(&compositor20, NULL, 0, NULL, 0) == 7);
	float told = rate(&system19, 0, VR_DISPLAY_FREQUENCY, NULL);
	CHECK(told > 23.9f && told < 24); // a third, though two tables were passed
	CHECK(rate(&system19, 1, VR_DISPLAY_FREQUENCY, NULL) == 71.82f); // not the headset's
}

// Two tables one after the other, the later one replaced first: each object keeps its own function.
static void one_size(void *o, uint32_t *w, uint32_t *h) { (void)o, *w = *h = 1000; }
static void two_size(void *o, uint32_t *w, uint32_t *h) { (void)o, *w = *h = 2000; }
static void neighbours(void)
{
	static void *both[20];
	struct object one = {both}, two = {both + 10};
	both[0] = (void *)one_size;
	both[10] = (void *)two_size;
	vr_replace((vr_table *)&two, 0, (void *)vr_get_size);
	vr_replace((vr_table *)&one, 0, (void *)vr_get_size);
	uint32_t w, h;
	vr_get_size((vr_table *)&one, &w, &h);
	CHECK(w == 1000);
	vr_get_size((vr_table *)&two, &w, &h);
	CHECK(w == 2000);
}

static void names(void)
{
	struct vr_slots s;
	uint32_t z[2];
	CHECK(vr_slots_of("IVRSystem_019", &s) && s.rate == 23 && s.size == 0 && s.wait == -1);
	CHECK(vr_slots_of("IVRSystem_015", &s) && s.rate == 22 && s.size == 0);
	CHECK(vr_slots_of("IVRSystem_022", &s) && s.rate == 22 && s.size == 0);
	CHECK(vr_slots_of("IVRSystem_026", &s) && s.rate == 23);
	CHECK(vr_slots_of("IVRSystem_006", &s) && s.rate == 20 && s.size == 1);
	CHECK(vr_slots_of("IVRCompositor_020", &s) && s.wait == 2 && s.rate == -1 && s.size == -1);
	CHECK(vr_slots_of("IVRCompositor_008", &s) && s.wait == 5);
	CHECK(vr_slots_of("IVRCompositor_029", &s) && s.wait == 2);
	const char *unknown[] = {"IVRSystem_018", "IVRSystem_027", "IVRCompositor_023", "IVRCompositor_030", "FnTable:IVRSystem_019", "IVROverlay_018", ""};
	for (unsigned i = 0; i < sizeof(unknown) / sizeof(unknown[0]); i++)
		CHECK(!vr_slots_of(unknown[i], &s));
	CHECK(vr_size_of("900x1000", z) && z[0] == 900 && z[1] == 1000);
	const char *bad[] = {NULL, "", "100", "0x0", "900x", "900x1000x3", "99999x900"};
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		CHECK(!vr_size_of(bad[i], z));
}

int main(void)
{
	names();
	rates();
	client();
	neighbours();
	if (!failed)
		printf("ok\n");
	return failed;
}
