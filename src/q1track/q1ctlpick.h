/*
 * q1ctlpick.h: one controller a hand, for all that comes after the sensors HAL (q1jedi.c, docs/controllers-native.md section 9).
 *
 * The SyncBoss takes more paired controllers than two: a Quest 1 and a Quest 2 controller of one hand can both be on. Meta's services
 * know one a hand, and each picked its own: with both on, neither worked (worn, 2026-12-23). So the HAL is told of one: the one in use
 * is connected, the others of its hand are paired and not connected, and what they send is not passed on. The one in use changes when it
 * goes away, or when a button of another one is pressed (the trigger or the grip pulled at least halfway counts), as between a Touch and
 * a Windows Mixed Reality controller (wmr_mode.h, WmrHotswap: the same rules): not for a touch or a motion.
 */
#ifndef Q1CTLPICK_H
#define Q1CTLPICK_H

#include <stdint.h>
#include <string.h>

#define Q1PICK_MAX 8
#define Q1PICK_IDLE_US 300000     /* nothing pressed on it for this long before: else no new press */
#define Q1PICK_IN_USE_US 500000   /* nothing pressed on the one in use for this long */
#define Q1PICK_COOLDOWN_US 1500000 /* since the last change */

/* libsyncboss's records, what is read of them (docs/controllers-native.md, sections 2 and 3) */
#define Q1PICK_INFO_SIZE 0x148 /* syncboss_input_device_info_t: id +0, connected +8, asleep +9, fw ok +10, type +12, side +16 (1 left, 2 right) */
#define Q1PICK_INFO_REST 0x14  /* from here on, known of a connected controller only */
enum { Q1PICK_REC_IMU = 3, Q1PICK_REC_INPUT = 8, Q1PICK_REC_11 = 11, Q1PICK_REC_LOSS = 20, Q1PICK_REC_ADC = 24 };

struct q1pick {
	struct q1pick_ctl {
		uint64_t id;
		int side, on, down;
		int64_t up_at, pressed_at;
	} c[Q1PICK_MAX];
	int n;
	uint64_t use[3];       /* by side: the one in use, 0 none */
	int64_t changed_at[3];
};

static inline struct q1pick_ctl *q1pick_find(struct q1pick *p, uint64_t id)
{
	for (int i = 0; i < p->n; i++)
		if (p->c[i].id == id)
			return &p->c[i];
	return 0;
}

static inline uint32_t q1pick_u32(const uint8_t *b)
{
	uint32_t v;
	memcpy(&v, b, 4);
	return v;
}

/* The library's list, as it gave it: becomes the one the HAL gets. */
static inline void q1pick_list(struct q1pick *p, uint8_t *info, int n, int64_t now_us)
{
	for (int i = 0; i < p->n; i++)
		p->c[i].on = 0;
	for (int i = 0; i < n; i++) {
		const uint8_t *e = info + (size_t)i * Q1PICK_INFO_SIZE;
		uint64_t id;
		memcpy(&id, e, 8);
		const uint32_t side = q1pick_u32(e + 16);
		struct q1pick_ctl *c = q1pick_find(p, id);
		if (side != 1 && side != 2)
			continue;
		if (!c) {
			if (p->n == Q1PICK_MAX) { /* the first one that is off goes */
				int k = 0;
				while (k < p->n - 1 && p->c[k].on)
					k++;
				memmove(&p->c[k], &p->c[k + 1], (size_t)(--p->n - k) * sizeof(p->c[0]));
			}
			c = &p->c[p->n++];
			memset(c, 0, sizeof(*c));
			c->id = id, c->up_at = now_us, c->pressed_at = -Q1PICK_IN_USE_US;
		}
		c->side = (int)side, c->on = e[8] != 0;
	}
	for (int side = 1; side <= 2; side++) {
		const struct q1pick_ctl *u = q1pick_find(p, p->use[side]);
		if (u && u->on && u->side == side)
			continue;
		p->use[side] = 0;
		for (int i = 0; i < p->n && !p->use[side]; i++)
			if (p->c[i].on && p->c[i].side == side)
				p->use[side] = p->c[i].id, p->changed_at[side] = now_us;
	}
	for (int i = 0; i < n; i++) {
		uint8_t *e = info + (size_t)i * Q1PICK_INFO_SIZE;
		uint64_t id;
		memcpy(&id, e, 8);
		const uint32_t side = q1pick_u32(e + 16);
		if ((side == 1 || side == 2) && e[8] && id != p->use[side]) {
			e[8] = e[9] = e[10] = 0;
			memset(e + Q1PICK_INFO_REST, 0, Q1PICK_INFO_SIZE - Q1PICK_INFO_REST);
		}
	}
}

/* Two or more of one hand are on: a press may change the one in use */
static inline int q1pick_choice(const struct q1pick *p)
{
	int n[3] = {0, 0, 0};
	for (int i = 0; i < p->n; i++)
		n[p->c[i].side] += p->c[i].on;
	return n[1] > 1 || n[2] > 1;
}

/* A record of the stream: 0 to keep it from the HAL (a controller that is not in use); *changed: another one is in use now, the HAL's
 * list has to be made again. */
static inline int q1pick_record(struct q1pick *p, uint32_t type, const uint8_t *data, int64_t now_us, int *changed)
{
	uint64_t id;
	if (type != Q1PICK_REC_IMU && type != Q1PICK_REC_INPUT && type != Q1PICK_REC_11 && type != Q1PICK_REC_LOSS && type != Q1PICK_REC_ADC)
		return 1;
	memcpy(&id, data, 8);
	struct q1pick_ctl *c = q1pick_find(p, id);
	if (!c)
		return 1;
	if (type == Q1PICK_REC_INPUT) {
		float grip, trigger; /* 1 released, 0 pulled */
		memcpy(&grip, data + 48, 4), memcpy(&trigger, data + 52, 4);
		const int down = data[16] || data[17] || data[18] || data[19] || grip <= 0.5f || trigger <= 0.5f;
		const int edge = down && !c->down && now_us - c->up_at >= Q1PICK_IDLE_US;
		if (down)
			c->pressed_at = now_us;
		else if (c->down)
			c->up_at = now_us;
		c->down = down;
		const struct q1pick_ctl *u = q1pick_find(p, p->use[c->side]);
		if (edge && c->on && u != c && (!u || now_us - u->pressed_at >= Q1PICK_IN_USE_US) &&
		    now_us - p->changed_at[c->side] >= Q1PICK_COOLDOWN_US)
			p->use[c->side] = id, p->changed_at[c->side] = now_us, *changed = 1;
	}
	return !p->use[c->side] || p->use[c->side] == id;
}

#endif
