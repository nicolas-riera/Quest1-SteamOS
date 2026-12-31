/* The routines of guest_a64.S and guest_a64_math.c against plain ones, in qemu-aarch64 (tests/test_encore_a64.py). No C library: a routine that
 * reached into one would show. `engine_asked` counts the calls that a routine leaves to the engine. */
typedef unsigned int u32;
typedef unsigned long u64;
u64 engine_asked;
int toupper(int), tolower(int), isalpha(int), isdigit(int), isalnum(int), isxdigit(int), isspace(int), isupper(int), islower(int);
int iswalpha(u32), iswdigit(u32), iswalnum(u32), iswxdigit(u32), iswspace(u32), iswupper(u32), iswlower(u32), gettid(void), isnan(double), isnanf(float);
u32 towupper(u32), towlower(u32);
char *strchr(const char *, int);
u32 *wcschr(const u32 *, u32);
struct mutex { u32 state, owner, depth, rest[7]; };
int pthread_mutex_lock(struct mutex *), pthread_mutex_trylock(struct mutex *), pthread_mutex_unlock(struct mutex *);
float sinf(float), cosf(float);
void sincosf(float, float *, float *);

static long call(long n, long a, long b, long c)
{
	register long x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
	return x0;
}
static void end(int line)
{
	char t[16];
	int n = 0;
	for (int v = line; v; v /= 10)
		t[15 - ++n] = '0' + v % 10;
	t[15] = '\n';
	if (line)
		call(64, 1, (long)(t + 15 - n), n + 1);
	call(93, line != 0, 0, 0);
	__builtin_unreachable();
}
#define CHECK(c) do { if (!(c)) end(__LINE__); } while (0)
static int asked(void)
{
	const int n = (int)engine_asked;
	engine_asked = 0;
	return n;
}

static int in(int c, int a, int b) { return c >= a && c <= b; }
static void letters(void)
{
	for (int c = -300; c < 400; c++) {
		const int up = in(c, 'A', 'Z'), low = in(c, 'a', 'z'), dig = in(c, '0', '9'), hex = dig || in(c, 'a', 'f') || in(c, 'A', 'F'), sp = c == ' ' || in(c, 9, 13);
		CHECK(toupper(c) == (low ? c - 32 : c) && tolower(c) == (up ? c + 32 : c));
		CHECK(isalpha(c) == (up || low) && isdigit(c) == dig && isalnum(c) == (up || low || dig) && isxdigit(c) == hex && isspace(c) == sp && isupper(c) == up && islower(c) == low);
		CHECK(!asked());
		const int away = c < 0 || c > 127;
		const u32 r[] = {iswalpha(c), iswdigit(c), iswalnum(c), iswxdigit(c), iswspace(c), iswupper(c), iswlower(c), towupper(c), towlower(c)};
		CHECK(asked() == (away ? 9 : 0));
		if (!away)
			CHECK(r[0] == (u32)(up || low) && r[1] == (u32)dig && r[2] == (u32)(up || low || dig) && r[3] == (u32)hex && r[4] == (u32)sp && r[5] == (u32)up && r[6] == (u32)low &&
			      r[7] == (u32)(low ? c - 32 : c) && r[8] == (u32)(up ? c + 32 : c));
	}
}

static void strings(void)
{
	static char s[80];
	static u32 w[80];
	for (int len = 0; len < 70; len++) {
		for (int i = 0; i < 80; i++)
			w[i] = (unsigned char)(s[i] = i < len ? (char)(i % 5 + 200) : 0);
		for (int k = 0; k < 7; k++) {
			const int c = k < 5 ? k + 200 : k == 5 ? 0 : 'x';
			const int at = k < 5 ? (k < len ? k : -1) : k == 5 ? len : -1, seen = at >= 0 ? at : len;
			char *r = strchr(s, k & 1 ? c : c + 256); /* (only its low byte counts) */
			if (seen < 32)
				CHECK(!asked() && r == (at >= 0 ? s + at : 0));
			else
				CHECK(asked() == 1 && r == s + 32); /* the engine was asked for the rest: the test's returns its first argument */
			u32 *q = wcschr(w, c);
			if (seen < 32)
				CHECK(!asked() && q == (at >= 0 ? w + at : 0));
			else
				CHECK(asked() == 1 && q == w + 32);
		}
	}
}

static void locks(u32 *tid)
{
	const u32 me = *tid;
	CHECK(gettid() == (int)me && !asked());
	for (u32 type = 0; type < 3; type++) {
		struct mutex m = {type << 14, 0, 0, {7}};
		CHECK(pthread_mutex_lock(&m) == 0 && m.state == (type << 14 | 1) && m.owner == me && m.depth == 1 && !asked());
		if (type == 1) {
			CHECK(pthread_mutex_lock(&m) == 0 && m.depth == 2 && pthread_mutex_trylock(&m) == 0 && m.depth == 3);
			CHECK(pthread_mutex_unlock(&m) == 0 && pthread_mutex_unlock(&m) == 0 && m.depth == 1 && m.owner == me && m.state == 0x4001 && !asked());
			m.depth = ~0u;
			pthread_mutex_lock(&m);
			CHECK(asked() == 1 && m.depth == ~0u);
			m.depth = 1;
		} else {
			CHECK(pthread_mutex_trylock(&m) == 16 && !asked());
			pthread_mutex_lock(&m);
			CHECK(asked() == 1 && m.depth == 1);
		}
		CHECK(pthread_mutex_unlock(&m) == 0 && m.state == type << 14 && m.owner == 0 && !asked());
		pthread_mutex_unlock(&m); /* free: an error, the engine's */
		CHECK(asked() == 1);
		/* somebody else's */
		m = (struct mutex){type << 14 | 1, me + 1, 1, {7}};
		pthread_mutex_lock(&m);
		CHECK(asked() == 1 && pthread_mutex_trylock(&m) == 16 && !asked() && m.owner == me + 1);
		const int r = pthread_mutex_unlock(&m);
		CHECK(type ? asked() == 1 && m.owner == me + 1 : r == 0 && !asked() && m.state == 0);
		/* waited for: held by us, twice, then given back by the engine alone, which finds it as it was */
		m = (struct mutex){type << 14 | 2, me, type == 1 ? 2 : 1, {7}};
		if (type == 1)
			CHECK(pthread_mutex_unlock(&m) == 0 && !asked() && m.depth == 1);
		pthread_mutex_unlock(&m);
		CHECK(asked() == 1 && m.state == (type << 14 | 2) && m.owner == me && m.depth == 1 && m.rest[0] == 7);
	}
	for (u32 state = 0xc000; state < 0x10000; state += 0x3fff) { /* no type, and destroyed */
		struct mutex m = {state, 0, 0, {0}};
		pthread_mutex_lock(&m), pthread_mutex_trylock(&m), pthread_mutex_unlock(&m);
		CHECK(asked() == 3 && m.state == state && !m.owner);
	}
	pthread_mutex_lock(0), pthread_mutex_trylock(0), pthread_mutex_unlock(0);
	CHECK(asked() == 3);
	*tid = 0; /* a thread that has no number yet */
	struct mutex m = {0x4000, 0, 0, {0}};
	gettid(), pthread_mutex_lock(&m), pthread_mutex_trylock(&m);
	CHECK(asked() == 3 && m.state == 0x4000);
	*tid = me;
}

/* The sine by its series, in double: x within a few turns */
static double sine(double x)
{
	const double turn = 0x1.921fb54442d18p2;
	x -= (double)(long)(x / turn) * turn;
	double term = x, sum = x;
	for (int i = 1; i < 30; i++)
		sum += term *= -x * x / ((2 * i) * (2 * i + 1));
	return sum;
}
static float of(u32 v)
{
	union { u32 i; float f; } u = {v};
	return u.f;
}
static double away(double a, double b) { return a > b ? a - b : b - a; }
static void waves(void)
{
	for (int i = -6000; i <= 6000; i++) {
		const float x = (float)i * 0.0171f;
		const double s = sine(x), c = sine((double)x + 0x1.921fb54442d18p0);
		float a, b;
		sincosf(x, &a, &b);
		CHECK(away(sinf(x), s) < 7e-8 && away(cosf(x), c) < 7e-8 && away(a, s) < 7e-8 && away(b, c) < 7e-8);
	}
	/* past the fast way, both signs: the sine and cosine of 9830.398 as Python has them */
	CHECK(away(sinf(0x1.33333p13f), -0.34761326014995575) < 7e-8 && away(sinf(-0x1.33333p13f), 0.34761326014995575) < 7e-8);
	CHECK(away(cosf(0x1.33333p13f), -0.9376380012392411) < 7e-8 && away(cosf(-0x1.33333p13f), -0.9376380012392411) < 7e-8);
	for (u32 v = 0x43000000; v < 0x7f000000; v += 0x12345) {
		const float x = of(v), s = sinf(x), c = cosf(x);
		float a, b;
		sincosf(-x, &a, &b);
		CHECK(away((double)s * s + (double)c * c, 1) < 3e-7 && a == -s && b == c && sinf(-x) == -s);
	}
	CHECK(sinf(0) == 0 && cosf(0) == 1 && sinf(1e-30f) == 1e-30f && cosf(1e-30f) == 1 && 1 / sinf(-0.0f) < 0);
	const u32 odd[] = {0x7f800000, 0xff800000, 0x7fc00000};
	for (int i = 0; i < 3; i++) {
		float a, b;
		sincosf(of(odd[i]), &a, &b);
		CHECK(isnanf(sinf(of(odd[i]))) && isnanf(cosf(of(odd[i]))) && isnanf(a) && isnanf(b));
	}
	CHECK(isnan(0.0 / 0.0) && !isnan(1.0) && !isnan(1.0 / 0.0) && !isnanf(1.0f) && isnanf(of(0xffc00001)));
}

static u32 page[2048];
static u64 tls[4];
void test(void)
{
	page[0xff4 / 4] = 4711;
	tls[1] = (u64)page;
	asm volatile("msr tpidr_el0, %0" : : "r"(tls));
	letters();
	strings();
	locks(&page[0xff4 / 4]);
	waves();
	end(0);
}
