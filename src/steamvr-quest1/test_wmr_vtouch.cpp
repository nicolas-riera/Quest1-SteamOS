// Unit test of wmr_vtouch.h: the stand-in's LEDs drawn for Meta's tracker, the link from Meta's pose back to the WMR
// controller's body, and the coming captures.
// g++ -std=c++17 test_wmr_vtouch.cpp && ./a.out
#include <cstdio>
#include <random>

#include "wmr_vtouch.h"

using namespace q1vt;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

int main()
{
	// one camera at the origin looking down -z (the world's forward); a ring of 8 LEDs facing +z, 40 cm in front
	q1opt::Camera cam;
	q1opt::View v;
	v.cam = &cam, v.centre = V3(0, 0, 0), v.f = cam.f, v.worldFromCam = q1opt::RotY(M_PI);
	std::vector<Led> leds;
	for (int i = 0; i < 8; i++) {
		Led l;
		l.pos = V3(0.04 * cos(i * M_PI / 4), 0.04 * sin(i * M_PI / 4), 0), l.normal = V3(0, 0, 1);
		leds.push_back(l);
	}
	Pose P;
	P.p = V3(0.05, -0.02, -0.4);
	{
		std::vector<q1opt::View> views{v};
		const int idx[1] = {2};
		q1vtouch_set s{};
		Draw(P, leds, views, idx, 0.34, s);
		CHECK(s.count[2] == 8 && s.count[0] == 0);
		// each spot where its LED projects, as bright as a LED 40 cm away (clipped)
		for (int i = 0; i < 8; i++) {
			double x, y;
			const V3 d = (P.p + leds[i].pos).Unit();
			CHECK(cam.Project(v.worldFromCam.T() * d, x, y));
			CHECK(fabs(s.blob[2][i].x - x) < 1e-3 && fabs(s.blob[2][i].y - y) < 1e-3);
		}
		CHECK(s.blob[2][0].peak > 200 && s.blob[2][0].peak <= 230 && s.blob[2][0].sigma >= 0.9f);
		// turned away: nothing; a camera index out of range: nothing
		Pose Q = P;
		Q.R = q1opt::RotY(M_PI);
		q1vtouch_set t{};
		Draw(Q, leds, views, idx, 0.34, t);
		CHECK(t.count[2] == 0);
		const int bad[1] = {7};
		q1vtouch_set u{};
		Draw(P, leds, views, bad, 0.34, u);
		CHECK(u.count[0] + u.count[1] + u.count[2] + u.count[3] == 0);
		// both hands' LEDs in one camera: at most Q1VTOUCH_BLOBS
		q1vtouch_set w{};
		for (int k = 0; k < 8; k++)
			Draw(P, leds, views, idx, 0.34, w);
		CHECK(w.count[2] == Q1VTOUCH_BLOBS);
	}

	// Meta's pose of the stand-in: its frame a fixed offset from the drawn one (here its IMU, 2 cm along and turned 3
	// degrees), with some noise; learnt, it takes Meta's pose back to the body within a millimetre
	{
		std::mt19937 g(3);
		std::normal_distribution<double> N(0, 1);
		Pose X;
		X.R = q1opt::Exp(V3(0, 0.05, 0)), X.p = V3(0.0056, -0.0071, 0.0198);
		Link link;
		CHECK(!link.Known());
		for (int i = 0; i < 200; i++) {
			Pose d;
			d.R = q1opt::Exp(V3(0.3 * sin(i * 0.1), 0.7 * cos(i * 0.07), 0.2)), d.p = V3(0.1 * sin(i * 0.05), 1.2, -0.4);
			Pose m;
			m.R = d.R * X.R * q1opt::Exp(V3(N(g), N(g), N(g)) * 0.002);
			m.p = d.p + d.R * X.p + V3(N(g), N(g), N(g)) * 0.0005;
			link.Learn(d, m);
		}
		CHECK(link.Known());
		CHECK(fabs(link.TranslationM() - X.p.Norm()) < 0.001 && fabs(link.RotationDeg() - 0.05 * 180 / M_PI) < 0.3);
		Pose d;
		d.R = q1opt::Exp(V3(1.0, -0.5, 0.3)), d.p = V3(-0.2, 1.0, -0.3);
		Pose m;
		m.R = d.R * X.R, m.p = d.p + d.R * X.p;
		CHECK((link.Place(m, d.R) - d.p).Norm() < 0.001);
		CHECK(link.Off(d, m) < 0.001);
		// Meta's tracker on something else (40 cm away): not learnt
		const int n = link.Samples();
		Pose far = m;
		far.p = far.p + V3(0.4, 0, 0);
		link.Learn(d, far);
		CHECK(link.Samples() == n);
		link.Reset();
		CHECK(!link.Known() && link.Samples() == 0);
	}

	// Meta's tracker had the stand-in the wrong way round while the link was learnt (177 degrees, worn 2026-12-23), then
	// lets go of that while ours has lost it: the place still follows, whatever Meta's turn says
	{
		Link link;
		const V3 T(0.004, -0.006, 0.02);
		const M3 flipped = q1opt::RotY(177 * M_PI / 180);
		Pose d, m;
		for (int i = 0; i < 60; i++) {
			d.R = q1opt::Exp(V3(0.3 * sin(i * 0.1), 0.7 * cos(i * 0.07), 0.2)), d.p = V3(0.1 * sin(i * 0.05), 1.2, -0.4);
			m.R = d.R * flipped, m.p = d.p + d.R * T;
			link.Learn(d, m);
		}
		CHECK(link.Known() && link.RotationDeg() > 170);
		for (int i = 0; i < 60; i++) {
			d.R = q1opt::Exp(V3(0, 0.05 * i, 0.2)), d.p = V3(-0.2, 1.0 + 0.002 * i, -0.3);
			m.R = i < 20 ? d.R * flipped : d.R, m.p = d.p + d.R * T;
			CHECK((link.Place(m, d.R) - d.p).Norm() < 0.001);
		}
	}

	// the coming captures: the period followed (25 frames a second here), the last and the next two
	{
		Captures c;
		int64_t t = 1000000000;
		for (int i = 0; i < 40; i++, t += 40000000)
			c.Seen(t);
		CHECK(llabs(c.Period() - 40000000) < 500000);
		const int64_t last = t - 40000000;
		int64_t out[3];
		CHECK(c.Coming(last - 1000, out) == 3 && out[0] == last && llabs(out[1] - last - 40000000) < 500000);
		CHECK(c.Coming(last + 1000, out) == 2); // the last one is past
		c.Seen(last + 120000000); // two frame sets missed: the period stays
		CHECK(llabs(c.Period() - 40000000) < 500000);
		Captures none;
		CHECK(none.Coming(0, out) == 0);
	}
	// lost, then carried on by Meta's tracker whose place for it is 40 cm off (2026-12-21, worn): it stays where it was
	// lost and moves as Meta's moves it; found again, it fades to ours
	{
		Shown sh;
		double t = 10;
		for (int i = 0; i < 72; i++, t += 1.0 / 72)
			sh.Step(Shown::kOurs, V3(0.1 + 0.001 * i, 1.0, -0.3), t);
		const V3 lost = sh.At();
		V3 m(0.5, 1.1, -0.2); // Meta's place for it
		CHECK((sh.Step(Shown::kMeta, m, t) - lost).Norm() < 1e-9);
		for (int i = 0; i < 144; i++, t += 1.0 / 72) // 2 s carried, Meta's place moving 10 cm along x
			sh.Step(Shown::kMeta, m + V3(0.1 * i / 143, 0, 0), t);
		CHECK((sh.At() - (lost + V3(0.1, 0, 0))).Norm() < 1e-6); // only Meta's motion, from where it was lost
		const V3 ours(0.25, 1.0, -0.3), before = sh.At();
		CHECK((sh.Step(Shown::kOurs, ours, t) - before).Norm() < 0.03); // no jump at the return: a fade (2 cm of 10 in a frame)
		for (int i = 0; i < 36; i++, t += 1.0 / 72)
			sh.Step(Shown::kOurs, ours, t);
		CHECK((sh.At() - ours).Norm() < 0.001); // then ours within half a second
	}
	// put down out of sight, it goes to sleep (2026-12-23, worn): it stays where it is shown, though Meta's prediction had
	// taken it 30 cm from where ours saw it last, and though Meta's tracker still moves it for a while
	{
		Shown sh;
		CHECK(sh.Of(true, false, true, true) == Shown::kOurs); // asleep from the start: placed first
		const V3 last(0, 1, 0), meta(0.4, 1, 0);
		sh.Step(Shown::kOurs, last, 1);
		CHECK(sh.Of(false, true, false, false) == Shown::kMeta);
		sh.Step(Shown::kMeta, meta, 1.1);
		const V3 down = sh.Step(Shown::kMeta, meta + V3(0, -0.3, 0), 1.2);
		CHECK((down - V3(0, 0.7, 0)).Norm() < 1e-9);
		CHECK(sh.Of(false, true, false, true) == Shown::kHeld); // still: not Meta's any more
		CHECK(sh.Of(true, true, true, true) == Shown::kHeld);   // asleep, nothing moves it
		for (int i = 0; i < 100; i++)
			CHECK((sh.Step(Shown::kHeld, last, 1.3 + i * 0.011) - down).Norm() < 1e-9);
		CHECK((sh.Step(Shown::kMeta, V3(1, 1, 1), 2.5) - down).Norm() < 1e-9); // taken again out of sight: from there
		CHECK((sh.Step(Shown::kOurs, last, 2.511) - down).Norm() < 0.06);      // seen again: a fade, no jump
	}
	{
		Shown held; // held before it was ever shown: where it is said to be
		CHECK((held.Step(Shown::kHeld, V3(0.02, 1, 0), 1) - V3(0.02, 1, 0)).Norm() < 1e-9);
	}
	printf(fails ? "test_wmr_vtouch: %d failure(s)\n" : "test_wmr_vtouch: ok\n", fails);
	return fails ? 1 : 0;
}
