// test_pose_lead: vrserver's lead on driver_quest1's head poses (quest1_pose_lead.h), on synthetic readings. Exits 0 when
// every check passes. Build anywhere: cc -std=gnu11 -O2 -o test_pose_lead test_pose_lead.c
#include <stdio.h>

#include "quest1_pose_lead.h"

static int fails;

static void check(const char *what, bool ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

// Feeds n readings around base (a 0.3 ms wobble) and returns the lead given after the last one, -1 if none.
static int64_t feed(struct q1_pose_lead *s, int64_t base, int n)
{
	int64_t lead = -1;
	for (int i = 0; i < n; i++) {
		int64_t r;
		if (!q1_pose_lead(s, base + (i % 3 - 1) * 300000, &r))
			return -1;
		lead = r;
	}
	return lead;
}

static bool near(int64_t a, int64_t b, int64_t tol)
{
	return a >= b - tol && a <= b + tol;
}

int main(void)
{
	struct q1_pose_lead s = {0};
	int64_t lead = 0;
	check("no lead before a first reading", !q1_pose_lead(&s, -5, &lead));

	// SteamVR 2.17 (2026-11-12): ~37 ms
	check("a 37 ms lead", near(feed(&s, 37000000, 200), 37000000, 500000));

	// SteamVR 2.19.3 (2026-12-16): ~1.005 s; a 100 ms bound left every pose out
	struct q1_pose_lead t = {0};
	check("a 1.005 s lead", near(feed(&t, 1005000000, 200), 1005000000, 500000));

	// a pose vrserver has not taken yet reads a frame short: left out, the estimate stays
	int64_t before = t.est;
	q1_pose_lead(&t, 1005000000 - 13800000, &lead);
	check("a reading a frame short leaves the lead", lead == before);
	check("a reading at 0 or below gives the last lead", q1_pose_lead(&t, 0, &lead) && lead == before);
	check("a reading over 5 s is not a lead", q1_pose_lead(&t, 6000000000ll, &lead) && lead == before);

	// vrserver's convention changes for good: after 50 readings away, the estimate follows
	check("a lasting change is followed", near(feed(&t, 40000000, 200), 40000000, 500000));

	printf("%s\n", fails ? "FAILED" : "all passed");
	return fails != 0;
}
