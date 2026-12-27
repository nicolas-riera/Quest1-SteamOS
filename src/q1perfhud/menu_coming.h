// menu_coming.h: SteamVR's menu takes up to 20 s to come back after a game that needed nearly all of the memory, or over it (docs/performance.md, 2026-12-27,
// WEBAWAY_FILE in src/memguard/q1_webtrim.h), and nothing said so: a ring turns in front of the eyes until it is there. A cross in it ends the game,
// which is what most open the menu for: pointed at for a second, as SteamVR's own laser is for the dashboard only (tried: an overlay with
// MakeOverlaysInteractiveIfVisible, of a background application and of an overlay one, 2026-12-27).
// The ring turns too, with no cross, while such a game loads: SteamVR's own "Waiting..." panel is one of the menus' pages and goes with them, and the view was
// black for the rest of the loading, up to 50 s in Pistol Whip.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

struct MenuComing {
	static constexpr double kLongest = 45; //!< a menu that does not come: the ring goes
	static constexpr double kStalled = 2;  //!< a game without a picture for this long loads (SteamVR's panel comes after as much)
	bool away = false, ended = false; //!< ended: by the cross
	double until = 0, stalledSince = 0;
	//! away: the menus' processes are held back. asked: the button was pressed meanwhile. open: the dashboard is there.
	//! waiting: SteamVR waits for the game's next picture. true: the ring is shown
	bool Update(bool awayNow, bool asked, bool open, double now, bool waiting = false)
	{
		if (until <= now && ((away && !awayNow) || (awayNow && asked)))
			until = now + kLongest;
		away = awayNow;
		if (open)
			until = 0;
		stalledSince = !awayNow || !waiting ? 0 : stalledSince ? stalledSince : now;
		return Menu(now) || (stalledSince && now - stalledSince >= kStalled);
	}
	//! Whether the menu is what is on its way: only then the cross
	bool Menu(double now) const { return now < until; }
};

//! How far the cross is by being pointed at, 0 to 1: at 1 the game is ended
struct Dwell {
	static constexpr double kLong = 1.0;
	double since = 0;
	double Update(bool on, double now)
	{
		if (!on)
			since = 0;
		else if (!since)
			since = now;
		return on ? std::fmin(1, (now - since) / kLong) : 0;
	}
};

//! A ring of size x size pixels (BGRA, premultiplied by nothing: SteamVR blends by alpha), open at its end and fading towards it
inline std::vector<uint8_t> Ring(int size)
{
	std::vector<uint8_t> px((size_t)size * size * 4, 255);
	const double c = (size - 1) / 2.0, r = size * 0.38, half = size * 0.055;
	for (int y = 0; y < size; y++)
		for (int x = 0; x < size; x++) {
			const double dx = x - c, dy = y - c, d = std::fabs(std::hypot(dx, dy) - r);
			const double turn = std::atan2(dy, dx) / (2 * M_PI) + 0.5; // 0 to 1 around it
			double a = d < half - 0.5 ? 1 : d < half + 0.5 ? half + 0.5 - d : 0;
			a *= turn < 0.85 ? turn / 0.85 : 0;
			px[((size_t)y * size + x) * 4 + 3] = (uint8_t)(a * 255 + 0.5);
		}
	return px;
}

//! The cross, white on a dark disc: the same kind of picture
inline std::vector<uint8_t> Cross(int size)
{
	std::vector<uint8_t> px((size_t)size * size * 4, 0);
	const double c = (size - 1) / 2.0, disc = size * 0.48, arm = size * 0.17, half = size * 0.035;
	const auto cover = [](double inside) { return inside > 0.5 ? 1.0 : inside < -0.5 ? 0.0 : inside + 0.5; };
	for (int y = 0; y < size; y++)
		for (int x = 0; x < size; x++) {
			const double dx = x - c, dy = y - c, a = std::fabs(dx + dy) / M_SQRT2, b = std::fabs(dx - dy) / M_SQRT2;
			const double white = std::fmax(cover(std::fmin(half - a, arm * M_SQRT2 - b)), cover(std::fmin(half - b, arm * M_SQRT2 - a)));
			uint8_t *p = &px[((size_t)y * size + x) * 4];
			p[0] = p[1] = p[2] = (uint8_t)(24 + white * 231);
			p[3] = (uint8_t)(cover(disc - std::hypot(dx, dy)) * (200 + white * 55) + 0.5);
		}
	return px;
}

//! Where one points: a white dot
inline std::vector<uint8_t> Dot(int size)
{
	std::vector<uint8_t> px((size_t)size * size * 4, 255);
	const double c = (size - 1) / 2.0;
	for (int i = 0; i < size * size; i++)
		px[(size_t)i * 4 + 3] = (uint8_t)(255 * std::fmin(1, std::fmax(0, size * 0.45 - std::hypot(i % size - c, i / size - c))));
	return px;
}

//! The game that Encore runs, whose program's number is in `file` (encore-run); 0: none
inline long EncoreGame(const char *file, const char *proc = "/proc")
{
	long pid = 0;
	char name[32] = "", path[64];
	if (FILE *f = std::fopen(file, "r")) {
		if (std::fscanf(f, "%ld", &pid) != 1)
			pid = 0;
		std::fclose(f);
	}
	if (pid <= 1)
		return 0;
	std::snprintf(path, sizeof(path), "%.32s/%ld/comm", proc, pid);
	if (FILE *f = std::fopen(path, "r")) {
		if (!std::fgets(name, sizeof(name), f))
			name[0] = 0;
		std::fclose(f);
	}
	return std::strcmp(name, "encore-cli\n") ? 0 : pid;
}
