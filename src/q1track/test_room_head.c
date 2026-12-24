/* q1room.h, room_apply_head: the head's rates in the room are those of the head's pose there, however C is turned.
 * Build anywhere: cc -std=gnu11 -O2 -o test_room_head test_room_head.c -lm */
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

#include "q1room.h"

/* the head at time t in E, looking 40 degrees aside and nodding at 2 rad/s while it moves */
static struct q1track_pose at(float t)
{
	struct q1track_pose p;
	memset(&p, 0, sizeof(p));
	const float yaw = 0.7f, pitch = -0.3f + 2.0f * t;
	const float a[4] = {0, sinf(yaw / 2), 0, cosf(yaw / 2)}, b[4] = {sinf(pitch / 2), 0, 0, cosf(pitch / 2)};
	q_mul(a, b, p.orientation);
	p.position[0] = 1.0f + 0.4f * t, p.position[1] = 1.6f, p.position[2] = -0.5f - 0.2f * t;
	p.angular_velocity[0] = 2.0f; /* the gyroscope's: the head's own x */
	p.linear_velocity[0] = 0.4f, p.linear_velocity[2] = -0.2f;
	return p;
}

int main(void)
{
	for (float deg = 0; deg < 181; deg += 45) {
		struct pose7 c = p_ident();
		c.q[1] = sinf(deg * 0.0087266f), c.q[3] = cosf(deg * 0.0087266f);
		c.p[0] = 1.37f, c.p[2] = -0.4f;
		const float dt = 0.05f;
		struct q1track_pose now = at(0), then = at(dt);
		room_apply_head(&c, &now);
		room_apply_head(&c, &then);
		/* the pose now carried on with its rates is the pose then: q exp(w dt), p + v dt */
		const float *w = now.angular_velocity;
		const float n = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]), s = sinf(n * dt / 2) / n;
		const float turn[4] = {w[0] * s, w[1] * s, w[2] * s, cosf(n * dt / 2)};
		float q[4], off = 0;
		q_mul(now.orientation, turn, q);
		for (int i = 0; i < 3; i++)
			off += fabsf(now.position[i] + now.linear_velocity[i] * dt - then.position[i]);
		printf("C turned by %3.0f degrees: %.3f degrees and %.2f mm off\n", deg, q_angle_deg(q, then.orientation), off * 1000);
		assert(q_angle_deg(q, then.orientation) < 0.1f && off < 1e-4f);
	}
	puts("ok");
	return 0;
}
