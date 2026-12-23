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
	puts(bad ? "FAILED" : "ok");
	return bad;
}
