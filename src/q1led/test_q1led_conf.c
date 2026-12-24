// q1-led's config file: what "override" is without the key (a fresh install showed it on, 2026-12-23)
#define main q1led_main
#include "q1led.c"
#undef main

static struct conf from(const char *text)
{
	char p[] = "/tmp/q1led-conf.XXXXXX";
	struct conf c;
	int fd = mkstemp(p);
	if (fd < 0 || write(fd, text, strlen(text)) < 0)
		exit(2);
	close(fd);
	conf_load(&c, p);
	unlink(p);
	return c;
}

int main(void)
{
	int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("FAILED: %s\n", #x); bad = 1; } } while (0)
	CHECK(!from("").override);
	CHECK(!from("effect=battery\n").override);
	struct conf c = from("effect=breathing\n");
	CHECK(c.override && !strcmp(c.shown, "breathing"));
	c = from("override=0\neffect=breathing\n");
	CHECK(!c.override && !strcmp(c.shown, "battery") && !strcmp(c.effect, "breathing"));
	CHECK(from("override=1\n").override);
	CHECK(!from("").override); // nothing is left of the file before
	// the shutdown's fade: dark, full at 0.8 s, dark again, no step a person would see at 50 a second
	CHECK(bye_level(0) < 0.01f && bye_level(0.8f) > 0.99f && bye_level(1.6f) < 0.01f);
	for (int i = 0; i < 400; i++)
		CHECK(fabsf(bye_level((i + 1) * 0.02f) - bye_level(i * 0.02f)) < 0.09f);
	// the boot animation. Every normal state it may start from and end in, as duties at the stock top (70)
	static const struct rgb normal[] = {{70, 70, 70}, {70, 19, 0}, {0, 70, 0}, {0, 0, 18}, {255, 0, 128}};
	for (int k = 0; k < 5; k++) {
		struct boot_anim b = {0};
		struct rgb n = normal[k], was = n;
		float at = 0, peak = 0;
		int steps = 0, writes = 0, prev[3] = {(int)n.r, (int)n.g, (int)n.b};
		for (double now = 100; now < 106; now += 0.025) {
			float g = boot_step(&b, now, 100, true, &at);
			struct rgb o = boot_mix(n, at, g, 70);
			if (now == 100)
				CHECK(o.r == n.r && o.g == n.g && o.b == n.b); // starts at the state before
			// no visible jump: a step of the eye's scale under 0.16 of the stock top, on each channel
			float v[3] = {o.r, o.g, o.b}, w[3] = {was.r, was.g, was.b};
			for (int i = 0; i < 3; i++) {
				CHECK(fabsf(powf(v[i] / 70, 1 / 2.2f) - powf(w[i] / 70, 1 / 2.2f)) < 0.16f);
				if ((int)lrintf(v[i]) != prev[i])
					writes++, prev[i] = (int)lrintf(v[i]);
			}
			was = o;
			steps += b.on;
			peak = fmaxf(peak, g);
		}
		CHECK(peak > 0.99f && !b.on);
		CHECK(was.r == n.r && was.g == n.g && was.b == n.b); // ends exactly at the normal state
		CHECK(steps * 0.025 > 4.9 && steps * 0.025 < 5.0);    // the movie's length
		CHECK(writes < 600);                                  // few writes: the boot is CPU-bound
		float at2 = 0;
		CHECK(boot_step(&b, 106, 100, true, &at2) == 0); // not again
	}
	// white to blue without going back: red only falls while the level holds, its share of blue always
	float share = 2;
	for (float x = 0.8f; x <= 3.6f; x += 0.01f) {
		struct rgb col = boot_color(x);
		CHECK(col.r / col.b <= share + 1e-5f);
		share = col.r / col.b;
	}
	CHECK(boot_color(0).r == boot_color(0).b && share == 0);
	// the pulse on the sound's peak
	CHECK(boot_color(2.8f).b > boot_color(2.3f).b + 0.2f && boot_color(2.8f).b > boot_color(3.6f).b + 0.2f);
	// started late: still fades in from the normal state, and ends with the movie
	{
		struct boot_anim b = {0};
		float at = 0;
		CHECK(boot_step(&b, 102, 100, true, &at) == 0 && b.on);
		CHECK(boot_step(&b, 102.5, 100, true, &at) > 0.99f);
		CHECK(boot_step(&b, 104.96, 100, true, &at) == 0 && !b.on);
	}
	// the movie stops early, or standby comes: back within BOOT_STOP, without a jump
	for (int why = 0; why < 2; why++) {
		struct boot_anim b = {0};
		float at = 0, was = 0;
		for (double now = 100; now < 102; now += 0.025)
			was = boot_step(&b, now, 100, true, &at);
		for (double now = 102; now < 102.5; now += 0.025) {
			float g = boot_step(&b, now, why ? 100 : 0, !why, &at);
			CHECK(g <= was && was - g < 0.15f);
			was = g;
		}
		CHECK(!b.on && was == 0);
	}
	// nothing from a file left behind (q1splash killed), no file, or what is not allowed
	{
		struct boot_anim b = {0};
		float at = 0;
		CHECK(boot_step(&b, 200, 100, true, &at) == 0 && !b.on);
		CHECK(boot_step(&b, 200, 0, true, &at) == 0 && !b.on);
		CHECK(boot_step(&b, 100.1, 100, false, &at) == 0 && !b.on);
	}
	struct sys s = {.level = 50};
	c = from("");
	CHECK(boot_allowed(&c, &s));
	c = from("effect=static\ncolor=ff0000\n");
	CHECK(boot_allowed(&c, &s));
	c = from("effect=off\n");
	CHECK(!boot_allowed(&c, &s));
	c = from("override=0\neffect=off\n");
	CHECK(boot_allowed(&c, &s)); // the override is off: the battery colours show
	c = from("effect=static\ncolor=000000\n");
	CHECK(!boot_allowed(&c, &s));
	c = from("effect=static\nbrightness=0\n");
	CHECK(!boot_allowed(&c, &s));
	c = from("");
	s.standby = true;
	CHECK(!boot_allowed(&c, &s));
	s = (struct sys){.level = 5};
	CHECK(!boot_allowed(&c, &s));
	// after days of the same effect: no jump as its time goes back, and each picture of 20 ms still is one step of 20 ms
	for (float speed = 0.5f; speed <= 2; speed *= 2) {
		struct conf e = from("effect=breathing\ncolors=ff0000,00ff00,0000ff\n");
		e.speed = speed;
		struct fx_state fx = {.next = 7200 / speed + 1}; // (an effect that waits for a moment just after)
		double t0 = 100, now = t0 + 7200 / speed - 0.5;
		struct rgb was = render(&e, &s, &fx, effect_time(&t0, now, speed, &fx), 0.02f);
		for (int i = 0; i < 100; i++) {
			struct rgb is = render(&e, &s, &fx, effect_time(&t0, now += 0.02, speed, &fx), 0.02f);
			CHECK(fabsf(is.r - was.r) < 0.1f && fabsf(is.g - was.g) < 0.1f && fabsf(is.b - was.b) < 0.1f);
			was = is;
		}
		CHECK(fabsf(fx.next - 1) < 0.01f);
		now = t0 + 400000;
		float a = effect_time(&t0, now, speed, &fx), b = effect_time(&t0, now + 0.02, speed, &fx);
		CHECK(a < 7200 / speed && fabsf(b - a - 0.02f) < 0.002f);
	}
	puts(bad ? "FAILED" : "ok");
	return bad;
}
