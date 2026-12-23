/* The sensors HAL's wait for a change of the controller list, through q1wmrhal, against a libsyncboss that ends its
 * wait as Meta's does (read in its code, 2026-12-21): with a call to syncboss_input_enumerate through its PLT, which is
 * q1wmrhal's. Once a stand-in had changed, q1wmrhal gave its own part of the generation twice and every wait returned at
 * once (the HAL's controller thread polled SyncBoss every 5 ms). Exit 0 when every check passes. */
#define _GNU_SOURCE /* before any header, as q1wmrhal.c wants it */
#include <stdint.h>
#include <stdio.h>

static void *fake_sym(const char *name);
#define REAL_SYM(name) fake_sym(name)
#define Q1VTHAL_SHM_PATH "/nonexistent/q1wmrhal-test-hal"
#define Q1WMR_SHM_PATH "/nonexistent/q1wmrhal-test-wmr"
#define Q1VTOUCH_SHM_PATH "/nonexistent/q1wmrhal-test-vtouch"
#define CAL_CACHE "/nonexistent/q1wmrhal-test-cal/%016llx"
static int logged;
#define LOG(...) (logged++)
#include "q1wmrhal.c"

static int fails;
#define CHECK(c, ...) \
	do { \
		if (!(c)) { \
			fails++; \
			printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf(__VA_ARGS__); \
			printf("\n"); \
		} \
	} while (0)

/* libsyncboss as the test drives it: its own generation, and how many wait slices it slept */
static uint32_t lib_gen = 48;
static int slept, lib_enumerates;

static int lib_enumerate(void *hal, struct sb_device *out, int *count, uint32_t *gen)
{
	lib_enumerates++;
	if (count)
		*count = 0;
	if (gen)
		*gen = lib_gen;
	return 0;
}

static int lib_wait(void *hal, uint32_t *gen, uint32_t timeout_ms, struct sb_device *out, int *count)
{
	if (*gen == lib_gen)
		slept += timeout_ms; /* nothing changed: the whole slice */
	return syncboss_input_enumerate(hal, out, count, gen); /* through the PLT: the preloaded one */
}

static int lib_exposure(void *hal, const struct sb_exposure *e)
{
	return 0;
}

static void *fake_sym(const char *name)
{
	if (!strcmp(name, "syncboss_camera_set_controller_exposure_gain_tag"))
		return (void *)lib_exposure;
	if (!strcmp(name, "syncboss_input_enumerate"))
		return (void *)lib_enumerate;
	if (!strcmp(name, "syncboss_input_wait_for_device_change_and_enumerate"))
		return (void *)lib_wait;
	return NULL;
}

static void wait_once(uint32_t *gen, uint32_t timeout_ms)
{
	struct sb_device out[8];
	int count = 8;
	CHECK(syncboss_input_wait_for_device_change_and_enumerate(NULL, gen, timeout_ms, out, &count) == 0, "wait failed");
}

int main(void)
{
	struct sb_device out[8];
	int count = 8;
	uint32_t gen;

	/* no stand-in ever: libsyncboss' generation as it is */
	CHECK(syncboss_input_enumerate(NULL, out, &count, &gen) == 0 && gen == lib_gen, "gen %u", gen);
	slept = 0;
	wait_once(&gen, 1000);
	CHECK(slept == 1000 && gen == lib_gen, "no change: slept %d ms, gen %u", slept, gen);

	/* stand-ins changed 73 times (the headset's case, 2026-12-21): the HAL gets the list again, once */
	g_vgen = 73;
	slept = 0;
	wait_once(&gen, 1000);
	const uint32_t ours = lib_gen + (73u << VGEN_SHIFT);
	CHECK(slept == 0 && gen == ours, "stand-in change: slept %d ms, gen %u (want %u)", slept, gen, ours);

	/* then nothing changes: every wait sleeps its whole time and gives the same generation back */
	for (int i = 0; i < 20; i++) {
		slept = 0;
		wait_once(&gen, 1000);
		CHECK(slept == 1000 && gen == ours, "wait %d: slept %d ms, gen %u (want %u)", i, slept, gen, ours);
	}

	/* a change of libsyncboss' own: seen, with our part kept */
	lib_gen++;
	slept = 0;
	wait_once(&gen, 1000);
	CHECK(slept == 0 && gen == lib_gen + (73u << VGEN_SHIFT), "list change: slept %d ms, gen %u", slept, gen);
	slept = 0;
	wait_once(&gen, 1000);
	CHECK(slept == 1000 && gen == lib_gen + (73u << VGEN_SHIFT), "after it: slept %d ms, gen %u", slept, gen);

	/* a call of the HAL itself, outside the wait: our part added */
	count = 8;
	CHECK(syncboss_input_enumerate(NULL, out, &count, &gen) == 0 && gen == lib_gen + (73u << VGEN_SHIFT), "gen %u", gen);

	/* the HAL asks for an exposure again and again: one line, not one a call */
	struct sb_exposure e;
	memset(&e, 0, sizeof(e));
	logged = 0;
	for (int i = 0; i < 100; i++) {
		e.cam[0].us = (uint16_t)(100 + i);
		CHECK(syncboss_camera_set_controller_exposure_gain_tag(NULL, &e) == 0, "exposure failed");
	}
	CHECK(logged == 1, "%d lines for 100 exposures", logged);

	printf("%s\n", fails ? "FAILED" : "all passed");
	return fails != 0;
}
