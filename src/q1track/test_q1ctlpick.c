/* q1ctlpick.h: one controller a hand, the last one a button was pressed on. Both hands the same way. */
#include <stdio.h>

#include "q1ctlpick.h"

static int fails;
#define CHECK(what, ok) do { if (!(ok)) { printf("FAILED: %s\n", what); fails++; } } while (0)

static uint8_t info[6][Q1PICK_INFO_SIZE];

static void entry(int i, uint64_t id, int side, int type, int on)
{
	const uint32_t s = (uint32_t)side, t = (uint32_t)type;
	memset(info[i], on ? 0x5a : 0, Q1PICK_INFO_SIZE);
	memcpy(info[i], &id, 8);
	info[i][8] = (uint8_t)on, info[i][9] = 0, info[i][10] = 1;
	memcpy(info[i] + 12, &t, 4), memcpy(info[i] + 16, &s, 4);
}

static int record(struct q1pick *p, uint64_t id, int button, float trigger, double t, int *changed)
{
	uint8_t d[96] = {0};
	const float released = 1.0f;
	*changed = 0;
	memcpy(d, &id, 8);
	d[16] = (uint8_t)button;
	memcpy(d + 48, &released, 4), memcpy(d + 52, &trigger, 4);
	return q1pick_record(p, Q1PICK_REC_INPUT, d, (int64_t)(t * 1e6), changed);
}

static void hand(int side)
{
	const int other = 3 - side;
	const uint64_t q1 = 0xd4, q2 = 0xa2, far = 0x59;
	struct q1pick p;
	int changed;
	memset(&p, 0, sizeof(p));
	/* the Quest 1 controller of the hand off, the Quest 2 one on, the other hand's on */
	entry(0, far, other, 2, 1), entry(1, q2, side, 4, 1), entry(2, q1, side, 2, 0);
	q1pick_list(&p, info[0], 3, 0);
	CHECK("one on for each hand: as it is", info[0][8] && info[1][8] && !info[2][8] && info[1][0x20] == 0x5a);
	CHECK("no choice to make", !q1pick_choice(&p));
	/* the Quest 1 one comes on too: the one in use stays, whatever the order */
	entry(0, q1, side, 2, 1), entry(1, q2, side, 4, 1), entry(2, far, other, 2, 1);
	q1pick_list(&p, info[0], 3, 10000000);
	CHECK("both on: one connected, the one that was", !info[0][8] && info[1][8] && info[2][8]);
	CHECK("the other as one that is only paired", info[0][0x20] == 0 && info[0][0x140] == 0 && info[0][0] == q1 && info[0][12] == 2);
	CHECK("a press may change it", q1pick_choice(&p));
	CHECK("what it sends is not passed on", !record(&p, q1, 0, 1, 20, &changed) && !changed);
	CHECK("what the others send is", record(&p, q2, 0, 1, 20, &changed) && record(&p, far, 1, 1, 20, &changed) && !changed);
	/* a list is picked from once: the same one given again would say that the other is off, and its press would be nothing */
	entry(0, q1, side, 2, 1), entry(1, q2, side, 4, 1), entry(2, far, other, 2, 1);
	q1pick_list(&p, info[0], 3, 20500000);
	CHECK("still both on, to the one that picks", q1pick_choice(&p) && q1pick_find(&p, q1)->on);
	/* the trigger touched, then pulled */
	CHECK("a light pull is no press", !record(&p, q1, 0, 0.7f, 21, &changed) && !changed);
	CHECK("a pull is", record(&p, q1, 0, 0.3f, 22, &changed) && changed);
	entry(0, q1, side, 2, 1), entry(1, q2, side, 4, 1), entry(2, far, other, 2, 1);
	q1pick_list(&p, info[0], 3, 22100000);
	CHECK("the pressed one is connected now, the other hand's too", info[0][8] && !info[1][8] && info[2][8]);
	record(&p, q1, 0, 1, 22.5, &changed);
	/* back at once: no; while the one in use is pressed: no; then yes */
	record(&p, q2, 0, 1, 22.5, &changed);
	record(&p, q2, 1, 1, 23.0, &changed);
	CHECK("not back within the cooldown", !changed);
	record(&p, q2, 0, 1, 23.1, &changed);
	record(&p, q1, 1, 1, 30, &changed), record(&p, q2, 1, 1, 30.1, &changed);
	CHECK("not while the one in use is pressed", !changed);
	record(&p, q1, 0, 1, 31, &changed), record(&p, q2, 0, 1, 31, &changed);
	record(&p, q2, 1, 1, 32, &changed);
	CHECK("then it is", changed && p.use[side] == q2 && p.use[other] == far);
	/* its battery out: the other one at once, no press */
	entry(0, q1, side, 2, 1), entry(1, far, other, 2, 1), entry(2, q2, side, 4, 0);
	q1pick_list(&p, info[0], 3, 40000000);
	CHECK("the one in use goes away: the other takes the hand", info[0][8] && info[1][8] && !info[2][8] && p.use[side] == q1);
	/* unpaired, gone from the list */
	entry(0, far, other, 2, 1);
	q1pick_list(&p, info[0], 1, 50000000);
	CHECK("none left", !p.use[side] && p.use[other] == far);
}

int main(void)
{
	hand(1);
	hand(2);
	struct q1pick p;
	int changed = 0;
	memset(&p, 0, sizeof(p));
	const uint8_t none[96] = {0};
	CHECK("the headset's own records pass", q1pick_record(&p, 0, none, 0, &changed) && q1pick_record(&p, 14, none, 0, &changed));
	CHECK("so do those of a controller not listed yet", q1pick_record(&p, Q1PICK_REC_IMU, none, 0, &changed));
	for (int i = 0; i < 40; i++) { /* more controllers than there is room for, paired and unpaired over the months */
		entry(0, 100 + (uint64_t)i, 1, 2, 1);
		q1pick_list(&p, info[0], 1, i);
	}
	CHECK("the newest is in use", p.n <= Q1PICK_MAX && p.use[1] == 139);
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
