// Unit test of quest1_cpu_floor.h: the big cluster's floor goes on and back off through its first core that has a
// policy, and nothing else is touched.
// Build: gcc -std=gnu11 -O2 test_cpu_floor.c -o test_cpu_floor
#include "quest1_cpu_floor.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

static char root[64];

static void
put(int cpu, const char *name, const char *value)
{
	char p[256];
	snprintf(p, sizeof(p), "%s/cpu%d", root, cpu);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/cpu%d/cpufreq", root, cpu);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/cpu%d/cpufreq/%s", root, cpu, name);
	FILE *f = fopen(p, "w");
	fputs(value, f);
	fclose(f);
}

static long
get(int cpu, const char *name)
{
	char p[256];
	snprintf(p, sizeof(p), "%s/cpu%d/cpufreq/%s", root, cpu, name);
	FILE *f = fopen(p, "r");
	long v = -2;
	if (f != NULL) {
		if (fscanf(f, "%ld", &v) != 1) {
			v = -3;
		}
		fclose(f);
	}
	return v;
}

int
main(void)
{
	strcpy(root, "/tmp/q1cpufloorXXXXXX");
	if (mkdtemp(root) == NULL) {
		return 1;
	}
	// no cluster at all: nothing written
	CHECK(q1_cpu_floor(root, true, false) == -1);
	CHECK(q1_cpu_floor(root, false, false) == -1);

	// cpu4 offline (no cpufreq directory), the policy through cpu5; the little cluster left alone
	put(0, "scaling_min_freq", "300000\n");
	put(5, "cpuinfo_min_freq", "300000\n");
	put(5, "scaling_min_freq", "300000\n");
	put(6, "cpuinfo_min_freq", "300000\n");
	put(6, "scaling_min_freq", "300000\n");
	CHECK(q1_cpu_floor(root, true, false) == Q1_VR_BIG_MIN_KHZ);
	CHECK(get(5, "scaling_min_freq") == Q1_VR_BIG_MIN_KHZ);
	CHECK(get(6, "scaling_min_freq") == 300000);
	CHECK(get(0, "scaling_min_freq") == 300000);
	CHECK(q1_cpu_floor(root, false, false) == 300000);
	CHECK(get(5, "scaling_min_freq") == 300000);

	// a Quest game: its clock while it runs, the cluster's own with the panels off
	CHECK(q1_cpu_floor(root, true, true) == Q1_GAME_BIG_MIN_KHZ);
	CHECK(get(5, "scaling_min_freq") == Q1_GAME_BIG_MIN_KHZ);
	CHECK(q1_cpu_floor(root, false, true) == 300000);
	char file[96], dir[96], comm[128];
	snprintf(file, sizeof(file), "%s/encore-game", root);
	snprintf(dir, sizeof(dir), "%s/4321", root);
	snprintf(comm, sizeof(comm), "%s/comm", dir);
	CHECK(!q1_quest_game(file, root));
	FILE *g = fopen(file, "w");
	fputs("4321\n", g);
	fclose(g);
	CHECK(!q1_quest_game(file, root)); // it ended, its file left behind
	mkdir(dir, 0755);
	g = fopen(comm, "w");
	fputs("bash\n", g);
	fclose(g);
	CHECK(!q1_quest_game(file, root)); // and its number is another's
	g = fopen(comm, "w");
	fputs("encore-cli\n", g);
	fclose(g);
	CHECK(q1_quest_game(file, root));

	// Monado killed with the floor on, then started again: off still goes back to the cluster's own lowest clock,
	// not to what scaling_min_freq held at start
	CHECK(q1_cpu_floor(root, true, false) == Q1_VR_BIG_MIN_KHZ);
	CHECK(q1_cpu_floor(root, false, false) == 300000);
	CHECK(get(5, "scaling_min_freq") == 300000);

	char cmd[96];
	snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	if (system(cmd) != 0) {
		fails++;
	}
	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
