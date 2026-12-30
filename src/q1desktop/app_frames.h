// app_frames.h: which application's window is looked at in VR, and when its pictures came (test_app_frames.cpp)
//
// q1apps shows the windows and sees each picture come; q1-perfhud lays the performance overlay on the window and says the application's own rate,
// as gamescope does for mangoapp on the Steam Frame. Until 2026-12-30 it said SteamVR's rate and hung before the eyes, whatever was looked at.
// Two files in the user's runtime folder: in one q1apps says what is looked at, in the other q1-perfhud puts its picture for that window. It has to be
// q1apps that shows it: SteamVR draws the windows of its menu after every other overlay, so one that q1-perfhud laid 1 cm before the window was behind it
// (seen worn). What lies on a window is a subview, and only the window's own process can make one.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

struct AppFramesPage
{
	static constexpr uint32_t kMagic = 0x51314146, kRing = 128; // "Q1AF"
	uint32_t magic;
	int32_t writer;    //!< q1apps' process
	uint32_t change;   //!< odd: the window's lines are being written; another one: another window
	uint32_t pid;      //!< the application's
	char overlay[32];  //!< its window's key in SteamVR; "": none is looked at
	uint32_t w, h;     //!< the window's pixels
	uint64_t count;    //!< pictures since it is looked at
	uint64_t at[kRing]; //!< when each of the last ones came, in ns
};

inline std::string AppFramesPath()
{
	const char *d = getenv("XDG_RUNTIME_DIR");
	return std::string(d && *d ? d : "/run/user/1000") + "/q1apps-frames";
}

//! A picture for the window that is looked at
struct AppHudPage
{
	static constexpr uint32_t kMagic = 0x51314148, kMost = 1280 * 720; // "Q1AH"
	uint32_t magic;
	int32_t writer;
	uint32_t change; //!< odd: being written
	uint32_t window; //!< AppFramesPage's change it is for
	int32_t x, y;    //!< its place, from the window's top left corner
	uint32_t w, h;   //!< 0: none
	uint32_t px[kMost]; //!< BGRA, the colours times their alpha, w a row
};

//! This file of the user's, as large as a T; null if it cannot be had
template <class T> T *AppPage(const std::string &path, bool write)
{
	const int fd = open(path.c_str(), (write ? O_RDWR | O_CREAT : O_RDONLY) | O_CLOEXEC | O_NOFOLLOW, 0600);
	struct stat st;
	if (fd < 0)
		return nullptr;
	const bool good = write ? !ftruncate(fd, sizeof(T)) : !fstat(fd, &st) && st.st_size >= (off_t)sizeof(T);
	void *p = good ? mmap(nullptr, sizeof(T), PROT_READ | (write ? PROT_WRITE : 0), MAP_SHARED, fd, 0) : MAP_FAILED;
	close(fd);
	return p == MAP_FAILED ? nullptr : (T *)p;
}

class AppHudWriter
{
public:
	~AppHudWriter() { Put(nullptr, 0, 0, 0, 0, 0, 0); }

	//! This picture on that window; w 0: none any more
	bool Put(const uint8_t *px, int stride, int w, int h, int x, int y, uint32_t window, const std::string &path = AppFramesPath() + "-hud")
	{
		if (!w && (!page || !page->w))
			return true;
		if (!page)
			page = AppPage<AppHudPage>(path, true);
		if (!page || w < 0 || h < 0 || (uint64_t)w * h > AppHudPage::kMost)
			return false;
		const uint32_t c = page->change | 1;
		__atomic_store_n(&page->change, c, __ATOMIC_SEQ_CST);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		page->writer = getpid(), page->window = window;
		page->x = x, page->y = y, page->w = w, page->h = h;
		for (int i = 0; i < h; i++)
			memcpy(page->px + (size_t)i * w, px + (size_t)i * stride, (size_t)w * 4);
		page->magic = AppHudPage::kMagic;
		__atomic_store_n(&page->change, c + 1, __ATOMIC_RELEASE);
		return true;
	}

private:
	AppHudPage *page = nullptr;
};

class AppHudReader
{
public:
	~AppHudReader()
	{
		if (page)
			munmap((void *)page, sizeof(*page));
	}
	int x = 0, y = 0, w = 0, h = 0; //!< the picture's; w 0: none
	std::vector<uint32_t> px;

	//! Looks for another picture for this window. True: there is one, or there is none any more.
	bool Look(uint32_t window, const std::string &path = AppFramesPath() + "-hud")
	{
		if (!page && !(page = AppPage<const AppHudPage>(path, false)))
			return false;
		const uint32_t c = __atomic_load_n(&page->change, __ATOMIC_ACQUIRE);
		if (c & 1)
			return false;
		const bool there = page->magic == AppHudPage::kMagic && page->w && page->window == window && (uint64_t)page->w * page->h <= AppHudPage::kMost &&
		                   !(kill(page->writer, 0) && errno == ESRCH);
		if (!there) {
			seen = c;
			const bool had = w;
			w = h = 0;
			return had;
		}
		if (c == seen && w)
			return false;
		const uint32_t nw = page->w, nh = page->h;
		const int nx = page->x, ny = page->y;
		if ((uint64_t)nw * nh > AppHudPage::kMost)
			return false;
		px.resize((size_t)nw * nh);
		memcpy(px.data(), page->px, px.size() * 4);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&page->change, __ATOMIC_RELAXED) != c) // written meanwhile: the next time
			return false;
		seen = c, x = nx, y = ny, w = nw, h = nh;
		return true;
	}

private:
	const AppHudPage *page = nullptr;
	uint32_t seen = 0;
};

class AppFramesWriter
{
public:
	bool Open(const std::string &path = AppFramesPath())
	{
		page = AppPage<AppFramesPage>(path, true);
		if (!page)
			return false;
		Look("", 0, 0, 0);
		page->writer = getpid();
		page->magic = AppFramesPage::kMagic;
		return true;
	}

	//! This window from now on, "" none. The same one again changes nothing.
	void Look(const std::string &overlay, uint32_t pid, uint32_t w, uint32_t h)
	{
		if (!page || (page->magic == AppFramesPage::kMagic && overlay == page->overlay && pid == page->pid))
			return;
		const uint32_t c = page->change | 1;
		__atomic_store_n(&page->change, c, __ATOMIC_SEQ_CST);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		memset(page->overlay, 0, sizeof(page->overlay));
		memcpy(page->overlay, overlay.data(), std::min(overlay.size(), sizeof(page->overlay) - 1));
		page->pid = pid, page->w = w, page->h = h;
		page->count = 0;
		__atomic_store_n(&page->change, c + 1, __ATOMIC_RELEASE);
		last = 0;
	}

	uint32_t Change() const { return page ? page->change : 0; }

	//! A picture of its. One that comes in pieces, or with its cursor drawn after it, is one: 2 ms.
	void Frame(uint64_t ns)
	{
		if (!page || !page->overlay[0] || (last && ns < last + 2000000))
			return;
		last = ns;
		const uint64_t n = page->count;
		__atomic_store_n(&page->at[n % AppFramesPage::kRing], ns, __ATOMIC_RELAXED);
		__atomic_store_n(&page->count, n + 1, __ATOMIC_RELEASE);
	}

private:
	AppFramesPage *page = nullptr;
	uint64_t last = 0;
};

class AppFramesReader
{
public:
	~AppFramesReader() { Close(); }

	struct Window
	{
		std::string overlay; //!< "": none
		uint32_t pid = 0, w = 0, h = 0, change = 0;
	};

	//! What is looked at now
	Window Now(const std::string &path = AppFramesPath())
	{
		Window r;
		if (page && kill(page->writer, 0)) // q1apps started again, or it is gone
			Close();
		if (!page && !Open(path))
			return r;
		const uint32_t c = __atomic_load_n(&page->change, __ATOMIC_ACQUIRE);
		if (c & 1)
			return was;
		r.change = c, r.pid = page->pid, r.w = page->w, r.h = page->h;
		char key[sizeof(page->overlay)];
		memcpy(key, page->overlay, sizeof(key));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&page->change, __ATOMIC_RELAXED) != c)
			return was;
		key[sizeof(key) - 1] = 0;
		r.overlay = key;
		if (r.change != was.change)
			seen = 0;
		return was = r;
	}

	//! How long each picture that has gone since the last call was there, in ns, oldest first
	std::vector<uint64_t> Frames()
	{
		std::vector<uint64_t> r;
		if (!page || was.overlay.empty())
			return r;
		const uint64_t n = __atomic_load_n(&page->count, __ATOMIC_ACQUIRE), kept = AppFramesPage::kRing - 8; // (8: written meanwhile)
		if (n < seen)
			seen = 0;
		uint64_t i = std::max(seen, n > kept ? n - kept : 0);
		for (i = std::max<uint64_t>(i, 1); i < n; i++) {
			const uint64_t a = __atomic_load_n(&page->at[(i - 1) % AppFramesPage::kRing], __ATOMIC_RELAXED),
			               b = __atomic_load_n(&page->at[i % AppFramesPage::kRing], __ATOMIC_RELAXED);
			if (b > a)
				r.push_back(b - a);
		}
		seen = n;
		return r;
	}

private:
	bool Open(const std::string &path)
	{
		page = AppPage<const AppFramesPage>(path, false);
		if (!page)
			return false;
		was = {}, seen = 0;
		if (page->magic != AppFramesPage::kMagic || kill(page->writer, 0))
			Close();
		return page != nullptr;
	}
	void Close()
	{
		if (page)
			munmap((void *)page, sizeof(AppFramesPage));
		page = nullptr;
		was = {};
	}
	const AppFramesPage *page = nullptr;
	Window was;
	uint64_t seen = 0;
};
