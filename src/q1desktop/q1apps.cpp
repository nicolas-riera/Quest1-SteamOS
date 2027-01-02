// q1apps: the apps Steam starts from its "+" menu, each in its own SteamVR dashboard overlay, as gamescope's
// OpenVR backend does on the Steam Frame. Steam runs them as they are, on its own X display (:1, an Xvfb):
// that display is also the screen Remote Play streams from the headset, which must not show them (on the Frame
// it shows the VR view). So (docs/desktop.md):
//  - a black window covers the whole display, above every app, letting the input through (empty input shape);
//    the X cursor is hidden;
//  - every top-level window of an app is redirected (Composite, automatic): its pixels stay in its own pixmap
//    even under that cover. Steam's own windows are left alone: its VR UI reads them through Composite itself,
//    and their pixmaps changing when q1apps came and went left Steam reading stale ones (no dashboard bar).
//    The apps' pixels are read with MIT-SHM where XDamage says they changed, except the windows of Vulkan apps whose
//    frames our X11 WSI hands over directly (q1frames.h): those are copied into the overlay on the GPU;
//  - windows are grouped by main window: each main window gets a dashboard overlay (its own tab), showing it with
//    its dialogs (WM_TRANSIENT_FOR) and its app's menus and tooltips (override-redirect, given to the app's front
//    group) on a black screen-sized canvas, its name and icon from the main window. Main windows fill the screen
//    (as gamescope's), dialogs are centered. Until 2026-12-15 an app (X client) had one overlay for all its windows:
//    a second main window (Chromium's task manager) covered the first with no way back to it, and closing the
//    overlay closed both (issue #83, user);
//  - the overlay's mouse, scroll and keyboard events become XTest input on :1: pointing at an overlay (or the
//    dashboard showing it) raises that group's windows under the cover and gives it the keyboard focus;
//  - closing an overlay from its control bar asks its group's windows to close (WM_DELETE_WINDOW). The app's last
//    group ends the app: its client is killed if still there 5 s later. A closed overlay is parked without a tab and
//    given to the next window, never destroyed (vrcompositor 2.19.3 frees a texture twice when a dashboard overlay it drew is destroyed);
//    once no app is left, q1apps exits (systemd starts it again), and SteamVR destroys the parked overlays itself;
//  - during a Remote Play session (Steam's stream threads exist) it makes SPECT_TRIGGER: Monado then writes the VR
//    view (NV12) to /dev/shm/quest1-spectator and q1screencast streams it from there, as the Frame streams what the
//    headset shows (comp_window_mdp.c spect_tick, src/q1screencast). The cover turns dark blue for the session: that
//    is what the stream shows when no VR frame comes (headset taken off and asleep), as the Frame's stream does. Its
//    cursor is empty, and it takes the pointer 1 s after the last laser input, so no app's cursor is streamed either.
// Usage (as steamos, SteamVR running): DISPLAY=:1 q1apps. Env: Q1A_HZ (max uploads per second per app, 72),
// Q1A_WIDTH (overlay width in m, 2.67), Q1A_DEBUG=1. Exits when SteamVR quits (systemd starts it again).
#include "app_frames.h"
#include "hud_over.h"
#include "nameless.h"
#include "q1frames.h"
#include "q1overlay.h"
#include "../memguard/q1_menuhold.h"

#include <X11/Xatom.h>
#include <X11/Xlib-xcb.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/shape.h>


#include <dirent.h>
#include <poll.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <cerrno>
#include <cstddef>

#include <map>
#include <set>

struct Rect {
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0; // [x0, x1) x [y0, y1)
	bool empty() const { return x1 <= x0 || y1 <= y0; }
	void add(const Rect &r)
	{
		if (r.empty())
			return;
		if (empty()) {
			*this = r;
			return;
		}
		x0 = std::min(x0, r.x0), y0 = std::min(y0, r.y0), x1 = std::max(x1, r.x1), y1 = std::max(y1, r.y1);
	}
	Rect cut(const Rect &r) const
	{
		return {std::max(x0, r.x0), std::max(y0, r.y0), std::min(x1, r.x1), std::min(y1, r.y1)};
	}
};

struct Win {
	XID client = 0;
	Window group = None; // the main window it goes with (itself for a main window): its overlay
	bool override_redirect = false;
	int x = 0, y = 0, w = 0, h = 0, depth = 24;
	Damage damage = None;
	Pixmap pixmap = None; // Composite's backing pixmap, named when first read, dropped on resize/unmap
	Rect rect() const { return {x, y, x + w, y + h}; }
};

struct App {
	XID client = 0;
	VROverlayHandle_t ov = k_ulOverlayHandleInvalid, thumb = k_ulOverlayHandleInvalid;
	std::string key, name;
	Surface surf;
	std::vector<uint8_t> canvas; // the app's windows on black, screen-sized, B,G,R,X
	Rect dirty;  // X damage
	Rect ddirty; // direct frames (q1frames.h)
	bool passed = false; // the overlay shows a direct window's own image (direct_upload)
	bool icon = false;
	double gone_since = 0, close_at = 0, last_upload = 0, last_check = 0;
	double show_until = 0, show_next = 0; //!< a parked overlay given to this app: ShowDashboard again until it is shown
	bool was_visible = false;
};

static Display *dpy;
static Window root, cover;
static int W, H;
static XID client_mask, own_client;
static int dmg_ev, dmg_err;
static std::map<Window, Win> wins; // mapped top-level windows but the cover
static std::map<Window, App> apps; // by group (a main window)
static std::set<XID> steam_clients; // X clients of Steam itself
static Window front; // the group raised under the cover, with the keyboard focus
static Nameless<Window> nameless; // main windows that have no panel yet
static AppFramesWriter looked_page; // for q1-perfhud
static Window looked; // the group it is told of
static AppHudReader hud_in; // from q1-perfhud: drawn into the picture of the window that is looked at (hud_over.h)
static HudGpu hud_gpu;
static Gfx gfx;
static bool gfx_ready;
static float width_m = 2.67f;
static double min_dt = 1.0 / 72; // the panels refresh at 72 Hz: a 60 fps app whose frames come a little unevenly
                                 // lost some under a 60 cap (2026-12-05)
static Atom a_pid, a_net_name, a_utf8, a_icon, a_protocols, a_delete;

struct Shm {
	XShmSegmentInfo info{};
	XImage *img = nullptr;
};
static Shm shm24, shm32;

// --- Remote Play spectator ---------------------------------------------------------------------------------

#define SPECT_TRIGGER "/tmp/quest1-spectator"

static struct {
	bool on = false;    // a Remote Play session runs
	double checked = 0; // last look at Steam's threads
	pid_t steam = 0;
	bool cover_catches = false; // the cover takes the pointer (its empty cursor is what gets streamed)
	double last_input = 0;
} spect;

// the headset asleep (taken off: Monado renders nothing) shows as this dark blue in the stream, as on the Frame
#define SPECT_IDLE_RGB 0x1b2838

static bool read_comm(const char *path, char *out, size_t n)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	bool ok = fgets(out, (int)n, f) != nullptr;
	fclose(f);
	return ok;
}

// Steam's Remote Play session: its video stream threads exist only while one runs (made when it starts)
static bool remote_play_session()
{
	char path[300], comm[32];
	if (spect.steam) {
		snprintf(path, sizeof(path), "/proc/%d/comm", spect.steam);
		if (!read_comm(path, comm, sizeof(comm)) || strcmp(comm, "steam\n"))
			spect.steam = 0;
	}
	if (!spect.steam) {
		DIR *d = opendir("/proc");
		for (dirent *e; d && (e = readdir(d));) {
			if (e->d_name[0] < '1' || e->d_name[0] > '9')
				continue;
			snprintf(path, sizeof(path), "/proc/%s/comm", e->d_name);
			struct stat st;
			if (read_comm(path, comm, sizeof(comm)) && !strcmp(comm, "steam\n") && stat(path, &st) == 0 &&
			    st.st_uid == getuid()) {
				spect.steam = atoi(e->d_name);
				break;
			}
		}
		if (d)
			closedir(d);
	}
	if (!spect.steam)
		return false;
	snprintf(path, sizeof(path), "/proc/%d/task", spect.steam);
	DIR *d = opendir(path);
	bool found = false;
	for (dirent *e; d && !found && (e = readdir(d));) {
		if (e->d_name[0] == '.')
			continue;
		char p2[300];
		snprintf(p2, sizeof(p2), "/proc/%d/task/%s/comm", spect.steam, e->d_name);
		found = read_comm(p2, comm, sizeof(comm)) && !strncmp(comm, "CGameStreamVide", 15);
	}
	if (d)
		closedir(d);
	return found;
}

static void cover_input(bool catches)
{
	if (spect.cover_catches == catches)
		return;
	spect.cover_catches = catches;
	if (catches) {
		XFixesSetWindowShapeRegion(dpy, cover, ShapeInput, 0, 0, None); // its whole area
	} else {
		XserverRegion none = XFixesCreateRegion(dpy, nullptr, 0);
		XFixesSetWindowShapeRegion(dpy, cover, ShapeInput, 0, 0, none);
		XFixesDestroyRegion(dpy, none);
	}
	XFlush(dpy);
}

// once a loop: the session's start and end (checked every second)
static void spect_poll(double t)
{
	if (t - spect.checked >= 1) {
		spect.checked = t;
		bool on = remote_play_session();
		if (on != spect.on) {
			spect.on = on;
			fprintf(stderr, "q1apps: Remote Play session %s\n", on ? "started: the VR view is streamed" : "ended");
			if (on) {
				int fd = open(SPECT_TRIGGER, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
				if (fd >= 0)
					close(fd);
			} else {
				unlink(SPECT_TRIGGER);
				cover_input(false);
			}
			XSetWindowBackground(dpy, cover, on ? SPECT_IDLE_RGB : BlackPixel(dpy, DefaultScreen(dpy)));
			XClearWindow(dpy, cover);
			XFlush(dpy);
		}
	}
	if (spect.on && !spect.cover_catches && t - spect.last_input > 1)
		cover_input(true);
}

// laser input for an app: the pointer must reach the apps again
static void spect_input(double t)
{
	spect.last_input = t;
	cover_input(false);
}

static int on_x_error(Display *, XErrorEvent *e)
{
	// windows come and go between an event and our requests about them
	DBG("X error %d (request %d.%d) on 0x%lx\n", e->error_code, e->request_code, e->minor_code, e->resourceid);
	return 0;
}

static XID client_of(Window w) { return w & ~client_mask; }

static void shm_init(Shm &s, int depth)
{
	XVisualInfo vi;
	if (!XMatchVisualInfo(dpy, DefaultScreen(dpy), depth, TrueColor, &vi))
		return; // no such visual: no window of that depth either
	s.img = XShmCreateImage(dpy, vi.visual, depth, ZPixmap, nullptr, &s.info, W, H);
	if (!s.img)
		die("XShmCreateImage failed");
	s.info.shmid = shmget(IPC_PRIVATE, (size_t)s.img->bytes_per_line * H, IPC_CREAT | 0600);
	if (s.info.shmid < 0)
		die("shmget failed");
	s.info.shmaddr = s.img->data = (char *)shmat(s.info.shmid, nullptr, 0);
	s.info.readOnly = False;
	if (!XShmAttach(dpy, &s.info))
		die("XShmAttach failed");
	XSync(dpy, False);
	shmctl(s.info.shmid, IPC_RMID, nullptr); // gone once both sides detach
}

static std::string window_name(Window w, const char *none = "App")
{
	std::string name;
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = nullptr;
	if (XGetWindowProperty(dpy, w, a_net_name, 0, 256, False, a_utf8, &type, &format, &n, &after, &data) ==
	        Success && data && n) {
		name.assign((char *)data, n);
	}
	if (data)
		XFree(data);
	if (name.empty()) { // older X apps set only WM_NAME
		char *n = nullptr;
		if (XFetchName(dpy, w, &n) && n)
			name = n;
		if (n)
			XFree(n);
	}
	if (name.empty()) {
		XClassHint ch{};
		if (XGetClassHint(dpy, w, &ch)) {
			if (ch.res_class)
				name = ch.res_class;
			XFree(ch.res_name);
			XFree(ch.res_class);
		}
	}
	return name.empty() ? none : name;
}

//! The largest icon up to 256 px of a _NET_WM_ICON of n longs (each: its width, its height, its pixels): where it starts, n for none.
//! The sizes are the app's word: {2, 0xffffffff} went round for ever, as Xlib's longs carry the sign and the product was -2.
static unsigned long best_icon(const unsigned long *v, unsigned long n)
{
	unsigned long best = n, best_w = 0;
	for (unsigned long i = 0; i + 2 <= n;) {
		const unsigned long iw = v[i], ih = v[i + 1], left = n - i - 2;
		if (!iw || !ih || iw > left || ih > left / iw)
			break;
		if (iw <= 256 && iw > best_w) {
			best = i;
			best_w = iw;
		}
		i += 2 + iw * ih;
	}
	return best;
}

// _NET_WM_ICON (32-bit ARGB, in longs) as the overlay's dashboard thumbnail: the largest up to 256 px
static bool set_icon(App &a, Window w)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = nullptr;
	if (XGetWindowProperty(dpy, w, a_icon, 0, 1 << 20, False, XA_CARDINAL, &type, &format, &n, &after, &data) !=
	        Success || !data) {
		return false;
	}
	const unsigned long *v = (const unsigned long *)data;
	if (format != 32) // (Xlib then gives bytes or shorts, not longs)
		n = 0;
	const unsigned long best = best_icon(v, n);
	bool ok = false;
	if (best < n) {
		unsigned long iw = v[best], ih = v[best + 1];
		std::vector<uint8_t> rgba(iw * ih * 4);
		for (unsigned long p = 0; p < iw * ih; p++) {
			uint32_t c = (uint32_t)v[best + 2 + p];
			rgba[p * 4 + 0] = c >> 16, rgba[p * 4 + 1] = c >> 8, rgba[p * 4 + 2] = c, rgba[p * 4 + 3] = c >> 24;
		}
		ok = VROverlay()->SetOverlayRaw(a.thumb, rgba.data(), iw, ih, 4) == VROverlayError_None;
	}
	XFree(data);
	return ok;
}

static bool is_transient(Window w)
{
	Window t = None;
	return XGetTransientForHint(dpy, w, &t) && t != None;
}

// the group's windows, bottom to top
static std::vector<Window> app_windows(Window group)
{
	std::vector<Window> v;
	Window r, p, *kids = nullptr;
	unsigned n = 0;
	if (XQueryTree(dpy, root, &r, &p, &kids, &n)) {
		for (unsigned i = 0; i < n; i++)
			if (wins.count(kids[i]) && wins[kids[i]].group == group)
				v.push_back(kids[i]);
		XFree(kids);
	}
	return v;
}

static Window main_window(Window group)
{
	Window best = None;
	for (Window w : app_windows(group))
		if (!wins[w].override_redirect && !is_transient(w))
			best = w; // the topmost
	return best;
}

static void raise_cover()
{
	XRaiseWindow(dpy, cover);
}

static void bring_front(Window group)
{
	if (front == group)
		return;
	front = group;
	for (Window w : app_windows(group))
		XRaiseWindow(dpy, w);
	raise_cover();
	Window m = main_window(group);
	if (m)
		XSetInputFocus(dpy, m, RevertToPointerRoot, CurrentTime);
	XFlush(dpy);
	DBG("front: group 0x%lx\n", group);
}

static void mark(Window group, const Rect &r)
{
	auto it = apps.find(group);
	if (it != apps.end())
		it->second.dirty.add(r.cut({0, 0, W, H}));
}

//! The group of a root child we follow (None if not).
static Window group_of(Window top)
{
	auto it = wins.find(top);
	return it != wins.end() ? it->second.group : None;
}

static bool is_steam_window(Window w);

// --- direct frames (q1frames.h) ------------------------------------------------------------------------------
// A Vulkan app's frames straight from our X11 WSI's readback buffers, copied into the overlay on the GPU: through X
// each frame cost five CPU copies of the window, and with the panels on Chromium got 20 of a video's 60 frames a
// second to the overlay (2026-12-05). One connection per swapchain; its window is not drawn in X meanwhile.
struct Direct {
	Window win = None, top = None; // the swapchain's window, and its ancestor among the root's children
	uint32_t w = 0, h = 0, n = 0;
	VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
	VkImage img[Q1F_MAX_BUFFERS]{};
	VkDeviceMemory mem[Q1F_MAX_BUFFERS]{};
	// cur: in the overlay, kept (windows above it are copied over it again, so it is copied again too);
	// pending: the newest frame, not copied yet
	int cur = -1, pending = -1;
	int x = 0, y = 0;
	double placed_at = -1;
	bool has() const { return cur >= 0 || pending >= 0; }
	Rect rect() const { return {x, y, x + (int)w, y + (int)h}; }
};
static int lsock = -1;
static std::map<int, Direct> directs; // by socket

static void direct_send(int sock, uint32_t type, uint32_t index)
{
	q1f_msg m{type, index};
	send(sock, &m, sizeof(m), MSG_NOSIGNAL | MSG_DONTWAIT);
}

static Window top_of(Window w)
{
	for (;;) {
		Window r, parent, *kids = nullptr;
		unsigned nk;
		if (!XQueryTree(dpy, w, &r, &parent, &kids, &nk))
			return None;
		if (kids)
			XFree(kids);
		if (parent == root || parent == None)
			return w;
		w = parent;
	}
}

static void direct_place(Direct &d, double t)
{
	if (t - d.placed_at < 0.5)
		return;
	d.placed_at = t;
	Window child;
	int x, y;
	if (XTranslateCoordinates(dpy, d.win, root, 0, 0, &x, &y, &child))
		d.x = x, d.y = y;
}

static void direct_listen()
{
	lsock = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	sockaddr_un a{};
	a.sun_family = AF_UNIX;
	memcpy(a.sun_path + 1, Q1F_SOCKET, sizeof(Q1F_SOCKET) - 1);
	if (lsock < 0 || bind(lsock, (sockaddr *)&a, offsetof(sockaddr_un, sun_path) + sizeof(Q1F_SOCKET)) < 0 ||
	    listen(lsock, 8) < 0) {
		perror("q1apps: direct frames socket");
		if (lsock >= 0)
			close(lsock);
		lsock = -1;
	}
}

static void direct_accept()
{
	int s = accept4(lsock, nullptr, nullptr, SOCK_CLOEXEC);
	if (s < 0)
		return;
	q1f_hello h{};
	int fds[Q1F_MAX_BUFFERS], nfd = 0;
	char cbuf[CMSG_SPACE(sizeof(int) * Q1F_MAX_BUFFERS)];
	iovec iov{&h, sizeof(h)};
	msghdr mh{};
	mh.msg_iov = &iov;
	mh.msg_iovlen = 1;
	mh.msg_control = cbuf;
	mh.msg_controllen = sizeof(cbuf);
	pollfd p{s, POLLIN, 0};
	ssize_t got = poll(&p, 1, 200) == 1 ? recvmsg(s, &mh, MSG_CMSG_CLOEXEC) : -1;
	for (cmsghdr *c = got > 0 ? CMSG_FIRSTHDR(&mh) : nullptr; c; c = CMSG_NXTHDR(&mh, c))
		if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
			for (size_t i = 0; i < (c->cmsg_len - CMSG_LEN(0)) / sizeof(int); i++) {
				int fd;
				memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
				if (nfd < Q1F_MAX_BUFFERS)
					fds[nfd++] = fd;
				else
					close(fd);
			}
	ucred cr{};
	socklen_t crl = sizeof(cr);
	bool ok = got == (ssize_t)sizeof(h) && h.type == Q1F_HELLO && h.version == Q1F_VERSION && (int)h.count == nfd &&
		  !getsockopt(s, SOL_SOCKET, SO_PEERCRED, &cr, &crl) && cr.uid == getuid();
	if (!ok || !gfx_ready) { // not now (no overlay device yet): the WSI tries again later
		for (int i = 0; i < nfd; i++)
			close(fds[i]);
		close(s);
		return;
	}
	Direct d;
	d.win = h.window;
	d.w = h.width, d.h = h.height, d.n = h.count;
	d.format = (VkFormat)h.format;
	d.top = top_of(d.win);
	// at least 3: q1apps keeps one (cur) and the newest (pending), the app needs one to draw into
	ok = d.top != None && !is_steam_window(d.top) && h.count >= 3 && h.width && h.height && h.width <= 8192 &&
	     h.height <= 8192 && (h.format == VK_FORMAT_B8G8R8A8_UNORM || h.format == VK_FORMAT_B8G8R8A8_SRGB) &&
	     h.size >= (uint64_t)h.width * h.height * 4;
	int ni = 0;
	for (; ok && ni < nfd; ni++)
		if (!import_image(gfx, fds[ni], h.size, h.memory_type, h.width, h.height, d.format, h.usage, h.flags,
				  d.img[ni], d.mem[ni])) { // takes the fd
			ok = false;
			ni++;
			break;
		}
	if (!ok) {
		for (int i = 0; i < nfd; i++)
			if (i >= ni)
				close(fds[i]);
			else if (d.mem[i]) {
				vkFreeMemory(gfx.device, d.mem[i], nullptr);
				vkDestroyImage(gfx.device, d.img[i], nullptr);
			}
		fprintf(stderr, "q1apps: window 0x%lx: direct frames refused\n", d.win);
		direct_send(s, Q1F_ACCEPT, 0);
		close(s);
		return;
	}
	fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
	direct_send(s, Q1F_ACCEPT, 1);
	directs[s] = d;
	fprintf(stderr, "q1apps: window 0x%lx: frames directly from its app (%ux%u, %u buffers)\n", d.win, d.w, d.h, d.n);
}

static void direct_remove(int s)
{
	Direct &d = directs[s];
	direct_wait(gfx); // a copy may still read its buffers
	if (d.has())
		mark(group_of(d.top), d.rect()); // through X again from its next frame
	for (uint32_t i = 0; i < d.n; i++)
		if (d.mem[i]) {
			vkDestroyImage(gfx.device, d.img[i], nullptr);
			vkFreeMemory(gfx.device, d.mem[i], nullptr);
		}
	close(s);
	directs.erase(s);
}

static void direct_read(int s, double t)
{
	for (;;) {
		q1f_msg m;
		ssize_t n = recv(s, &m, sizeof(m), MSG_DONTWAIT);
		if (n < 0 && (errno == EAGAIN || errno == EINTR))
			return;
		if (n <= 0) {
			direct_remove(s);
			return;
		}
		Direct &d = directs[s];
		if (n != (ssize_t)sizeof(m) || m.type != Q1F_FRAME || m.index >= d.n)
			continue;
		if (d.pending >= 0 && d.pending != (int)m.index)
			direct_send(s, Q1F_DONE, d.pending); // never copied: a newer frame came first
		d.pending = m.index;
		direct_place(d, t);
		if (looked != None && group_of(d.top) == looked)
			looked_page.Frame((uint64_t)(t * 1e9));
		auto it = apps.find(group_of(d.top));
		if (it != apps.end())
			it->second.ddirty.add(d.rect().cut({0, 0, W, H}));
	}
}

//! Where the performance overlay is on this group's window; empty: it has none
static Rect hud_rect(Window group)
{
	return group != None && group == looked && hud_in.w ? Rect{hud_in.x, hud_in.y, hud_in.x + hud_in.w, hud_in.y + hud_in.h}.cut({0, 0, W, H}) : Rect();
}

static HudPicture hud_picture() { return {hud_in.px.data(), hud_in.x, hud_in.y, hud_in.w, hud_in.h}; }

//! Whether direct_upload gives the group's only window's own image to SteamVR (nothing of ours to draw).
static bool direct_passes(Window group)
{
	if (!hud_rect(group).empty())
		return false;
	std::vector<Window> ws = app_windows(group);
	int n = 0;
	bool full = false;
	for (auto &it : directs)
		if (ws.size() == 1 && it.second.top == ws[0] && it.second.has()) {
			n++;
			full = it.second.x == 0 && it.second.y == 0 && (int)it.second.w == W && (int)it.second.h == H;
		}
	return n == 1 && full;
}

//! q minus x, as up to 4 rectangles added to out.
static void subtract(const Rect &q, const Rect &x, std::vector<Rect> &out)
{
	Rect c = q.cut(x);
	if (c.empty()) {
		out.push_back(q);
		return;
	}
	if (q.y0 < c.y0)
		out.push_back({q.x0, q.y0, q.x1, c.y0});
	if (c.y1 < q.y1)
		out.push_back({q.x0, c.y1, q.x1, q.y1});
	if (q.x0 < c.x0)
		out.push_back({q.x0, c.y0, c.x0, c.y1});
	if (c.x1 < q.x1)
		out.push_back({c.x1, c.y0, q.x1, c.y1});
}

//! Whether window w (a root child) shows a direct frame: composite() leaves it out.
static bool direct_shown(Window w)
{
	for (auto &it : directs)
		if (it.second.top == w && it.second.has())
			return true;
	return false;
}

// The direct frames inside r of the group's windows, bottom to top. A group whose only window is one direct window
// filling the overlay (a browser's main window) has its image given to SteamVR as the overlay's texture as it is:
// SteamVR copies it, and q1apps copies nothing (*passed). Otherwise they are copied over the overlay's own image on the
// GPU, each clipped to r: r is redrawn whole, bottom to top, and nothing outside it is touched.
// A direct copy also leaves out the windows above it that are drawn from X (no direct frame shown): those keep what
// composite() put there.
// 2026-12-15 (issue #89): the copies were neither clipped nor kept out of the X windows above them. A direct window
// under r was copied whole: opening a Chromium submenu (r = the submenu's rows) copied the browser over the open menu,
// which vanished. And a submenu whose one frame came through X, just before its direct frames were accepted, was
// copied over by the browser, and stayed hidden. Menus showed only sometimes, flickered, or a submenu showed without
// its menu (user, worn).
static bool direct_upload(Window group, App &a, const Rect &r, bool *passed)
{
	*passed = false;
	std::vector<Window> ws = app_windows(group);
	std::vector<std::pair<int, Direct *>> ds;
	for (Window w : ws)
		for (auto &it : directs)
			if (it.second.top == w && it.second.has())
				ds.push_back({it.first, &it.second});
	bool waited = false;
	auto take = [&](int sock, Direct &d) { // the newest frame becomes the shown one; the one shown before goes back
		if (d.pending < 0)
			return;
		if (d.cur >= 0 && d.cur != d.pending) {
			if (!waited) // the last copy (ours or SteamVR's) may still read it
				direct_wait(gfx), waited = true;
			direct_send(sock, Q1F_DONE, d.cur);
		}
		d.cur = d.pending;
		d.pending = -1;
	};
	const Rect hud = hud_rect(group);
	if (hud.empty() && ws.size() == 1 && ds.size() == 1 && ds[0].second->x == 0 && ds[0].second->y == 0 &&
	    (int)ds[0].second->w == W && (int)ds[0].second->h == H) {
		Direct &d = *ds[0].second;
		take(ds[0].first, d);
		VRVulkanTextureData_t vk{};
		vk.m_nImage = (uint64_t)d.img[d.cur];
		vk.m_pDevice = gfx.device;
		vk.m_pPhysicalDevice = gfx.phys;
		vk.m_pInstance = gfx.instance;
		vk.m_pQueue = gfx.queue;
		vk.m_nQueueFamilyIndex = gfx.family;
		vk.m_nWidth = d.w;
		vk.m_nHeight = d.h;
		vk.m_nFormat = d.format;
		vk.m_nSampleCount = 1;
		Texture_t tex = {&vk, TextureType_Vulkan, ColorSpace_Auto};
		VROverlay()->SetOverlayTexture(a.ov, &tex); // SteamVR's copy goes on our queue
		direct_fence(gfx); // done when that copy is: the frame can go back then
		*passed = true;
		return true;
	}
	std::vector<DirectCopy> v;
	for (size_t i = 0; i < ws.size(); i++)
		for (auto &p : ds) {
			Direct &d = *p.second;
			Rect dr = d.rect().cut(r);
			if (d.top != ws[i] || dr.empty())
				continue;
			take(p.first, d);
			std::vector<Rect> parts{dr}, next;
			for (size_t j = i + 1; j < ws.size(); j++) {
				if (direct_shown(ws[j]))
					continue;
				next.clear();
				for (const Rect &q : parts)
					subtract(q, wins[ws[j]].rect(), next);
				parts.swap(next);
			}
			for (const Rect &q : parts)
				v.push_back({d.img[d.cur], d.w, d.h, d.x, d.y, q.x0, q.y0, q.x1, q.y1});
		}
	if (v.empty() || !upload_direct(gfx, a.surf, v))
		return false;
	// The overlay over what was just copied, once for each pixel: a window's copy may lie under another one's
	std::vector<Rect> on, next;
	for (const DirectCopy &c : v) {
		std::vector<Rect> parts{Rect{std::max(c.cx0, c.x), std::max(c.cy0, c.y), std::min(c.cx1, c.x + (int)c.w), std::min(c.cy1, c.y + (int)c.h)}.cut(hud)};
		if (parts[0].empty())
			continue;
		for (const Rect &q : on) {
			next.clear();
			for (const Rect &part : parts)
				subtract(part, q, next);
			parts.swap(next);
		}
		on.insert(on.end(), parts.begin(), parts.end());
	}
	if (!on.empty()) {
		std::vector<HudPart> parts;
		for (const Rect &q : on)
			parts.push_back({q.x0, q.y0, q.x1, q.y1});
		static bool said;
		if (!hud_gpu.Draw(gfx.instance, vkGetInstanceProcAddr, gfx.phys, gfx.device, gfx.family, gfx.queue, a.surf.image, a.surf.format, W, H, hud_picture(), parts) && !said)
			said = true, fprintf(stderr, "q1apps: the performance overlay cannot be drawn on this window\n");
	}
	return true;
}

// A closed app's overlay is parked (no dashboard tab) and given to the next app instead of being destroyed.
// 2026-12-03 (issue #12, tools/headset-dev/ovloop.cpp): vrcompositor 2.19.3 dies during the 3rd textured dashboard
// overlay made after others were destroyed, every time, whatever the client does around DestroyOverlay; overlays that
// are never destroyed never set it off.
struct Parked {
	VROverlayHandle_t ov, thumb;
	std::string key;
	Surface surf;
};
static std::vector<Parked> parked;

static void app_create(Window group, XID client, Window w)
{
	App &a = apps[group];
	a.client = client;
	a.name = window_name(w);
	if (!gfx_ready) {
		gfx_init(gfx, (VkDeviceSize)W * H * 4);
		gfx_ready = true;
	}
	if (!parked.empty()) {
		Parked p = parked.back();
		parked.pop_back();
		a.ov = p.ov, a.thumb = p.thumb, a.key = p.key, a.surf = p.surf;
		VROverlay()->SetOverlayName(a.ov, a.name.c_str());
		static const uint8_t clear_px[4] = {0, 0, 0, 0}; // the last app's icon goes until this one's comes
		VROverlay()->SetOverlayRaw(a.thumb, (void *)clear_px, 1, 1, 4);
		VROverlay()->SetOverlayFlag(a.ov, VROverlayFlags_NoDashboardTab, false);
		VROverlay()->SetOverlayFlag(a.ov, VROverlayFlags_VisibleInDashboard, true); // its frame again (app_destroy)
		// The dashboard makes the frame once it sees the flag: a ShowDashboard sent before finds no frame ("Resolve ...
		// -> undefined" in vrwebhelper_systemui.txt) and the dashboard stays where it was. Asked again until shown.
		a.show_until = now_s() + 3;
		a.show_next = now_s() + 0.3;
	} else {
		char key[64];
		static unsigned made; // not the window: a parked overlay keeps its key, and its first window may come back
		snprintf(key, sizeof(key), "quest1.app.%u", made++);
		a.key = key;
		EVROverlayError oe = VROverlay()->CreateDashboardOverlay(a.key.c_str(), a.name.c_str(), &a.ov, &a.thumb);
		if (oe != VROverlayError_None) {
			fprintf(stderr, "q1apps: CreateDashboardOverlay(%s): %s\n", key,
			        VROverlay()->GetOverlayErrorNameFromEnum(oe));
			a.ov = k_ulOverlayHandleInvalid;
			return;
		}
		overlay_setup(a.ov, width_m, W, H);
		surface_init(gfx, a.surf, W, H, true, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
	}
	a.canvas.assign((size_t)W * H * 4, 0);
	a.dirty = {0, 0, W, H};
	fprintf(stderr, "q1apps: \"%s\" (client 0x%lx, window 0x%lx) shown as %s\n", a.name.c_str(), client, group,
	        a.key.c_str());
	menuhold_wake(); // (the dashboard's pages may stand still beside a PC game)
	VROverlay()->ShowDashboard(a.key.c_str());
}

static void app_destroy(Window group)
{
	App &a = apps[group];
	fprintf(stderr, "q1apps: \"%s\" gone\n", a.name.c_str());
	if (a.ov != k_ulOverlayHandleInvalid) {
		// parked for the next app (above): no tab, nothing shown, and no frame. SteamVR's dashboard makes a frame (the
		// window around a dashboard overlay, with its buttons, resize handle and float/dock state) for each dashboard
		// overlay that has VisibleInDashboard (dashboard/chunk~8012d0c89.js, 2.19.3), and ends it when the flag goes:
		// with only the tab and the overlay hidden, a window the user had made floating stayed in the room after its
		// app closed, as an empty frame (2026-12-05, user). Cleared, the frame goes as it does for a destroyed overlay.
		if (VROverlay()->IsOverlayVisible(a.ov))
			VROverlay()->HideOverlay(a.ov);
		VROverlay()->SetOverlayFlag(a.ov, VROverlayFlags_VisibleInDashboard, false);
		VROverlay()->SetOverlayFlag(a.ov, VROverlayFlags_NoDashboardTab, true);
		VROverlay()->SetOverlayName(a.ov, "");
		parked.push_back({a.ov, a.thumb, a.key, a.surf});
	} else if (gfx_ready) {
		direct_wait(gfx); // a direct copy may still write it
		hud_gpu.Forget(a.surf.image);
		surface_destroy(gfx, a.surf);
	}
	apps.erase(group);
	if (front == group)
		front = None;
}

// Steam's own windows (its client and webhelper also draw on :1, e.g. Big Picture's window while it starts): not
// apps it launched, left alone (Steam's UI reaches the headset as its own overlays)
static unsigned long window_pid(Window w)
{
	Atom type;
	int format;
	unsigned long n, after, pid = 0;
	unsigned char *data = nullptr;
	if (XGetWindowProperty(dpy, w, a_pid, 0, 1, False, XA_CARDINAL, &type, &format, &n, &after, &data) == Success && data && n == 1)
		pid = *(unsigned long *)data;
	if (data)
		XFree(data);
	return pid;
}

//! `g` is the window that is looked at from now on, and what q1-perfhud has for it. The part of a window's picture where the overlay was, and where it
//! is, is made again.
static void hud_poll(Window g)
{
	if (g != looked) {
		mark(looked, hud_rect(looked));
		looked_page.Look(g != None ? apps[g].key : "", g != None ? window_pid(g) : 0, W, H);
	}
	const Rect was = g == looked ? hud_rect(g) : Rect();
	looked = g;
	if (hud_in.Look(looked_page.Change())) {
		mark(looked, was);
		mark(looked, hud_rect(looked));
	}
}

static bool is_steam_window(Window w)
{
	std::string cls;
	XClassHint ch{};
	if (XGetClassHint(dpy, w, &ch)) {
		cls = std::string(ch.res_name ? ch.res_name : "") + "/" + (ch.res_class ? ch.res_class : "");
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	for (auto &c : cls)
		c = tolower(c);
	if (cls == "steam/steam" || cls.rfind("steamwebhelper/", 0) == 0)
		return true;
	bool steam = false;
	if (const unsigned long pid = window_pid(w)) {
		char path[64], comm[32] = "";
		snprintf(path, sizeof(path), "/proc/%lu/comm", pid);
		FILE *f = fopen(path, "r");
		if (f) {
			if (fgets(comm, sizeof(comm), f))
				steam = !strcmp(comm, "steam\n") || !strcmp(comm, "steamwebhelper\n");
			fclose(f);
		}
	}
	return steam;
}

// The group a newly mapped window goes with: a main window is its own; a dialog goes with the main window it is for
// (WM_TRANSIENT_FOR, followed up a chain of dialogs); a menu or a tooltip (override-redirect), or a dialog for a window
// we do not follow, goes with its app's front group, else its app's topmost main window, else on its own.
static Window group_for(Window w, const Win &v)
{
	if (!v.override_redirect) {
		Window t = None;
		if (!XGetTransientForHint(dpy, w, &t) || t == None)
			return w;
		for (int i = 0; i < 8 && t != None; i++) {
			Window g = group_of(t);
			if (g == None) {
				Window top = top_of(t);
				g = top != None ? group_of(top) : None;
			}
			if (g != None)
				return g;
			Window next = None;
			if (!XGetTransientForHint(dpy, t, &next))
				break;
			t = next;
		}
	}
	auto f = apps.find(front);
	if (f != apps.end() && f->second.client == v.client)
		return front;
	Window best = None, r, p, *kids = nullptr;
	unsigned n = 0;
	if (XQueryTree(dpy, root, &r, &p, &kids, &n)) {
		for (unsigned i = 0; i < n; i++) {
			auto it = wins.find(kids[i]);
			if (it != wins.end() && kids[i] != w && it->second.client == v.client && it->second.group == kids[i])
				best = kids[i];
		}
		XFree(kids);
	}
	return best != None ? best : w;
}

//! A window of one of Steam's X clients is gone. With its last one the client is forgotten: the X server gives the ids of
//! a client that left to a later one, and an app that got them was ignored, under the cover.
static void steam_window_gone(Window w)
{
	auto it = steam_clients.find(client_of(w));
	if (it == steam_clients.end())
		return;
	Window r, p, *kids = nullptr;
	unsigned n = 0;
	bool left = !XQueryTree(dpy, root, &r, &p, &kids, &n);
	for (unsigned i = 0; i < n && !left; i++)
		left = kids[i] != w && client_of(kids[i]) == *it;
	if (kids)
		XFree(kids);
	if (!left)
		steam_clients.erase(it);
}

//! What the X server holds for a window that is not followed any more.
static void win_free(const Win &v)
{
	if (v.damage != None)
		XDamageDestroy(dpy, v.damage);
	if (v.pixmap != None)
		XFreePixmap(dpy, v.pixmap);
}

//! Window w goes into its group's panel, which is made with the group's first window.
static void win_shown(Window w)
{
	Win &v = wins[w];
	if (!apps.count(v.group)) {
		Lead(wins, w);
		if (v.group == w && NothingToShow(v.w, v.h, v.override_redirect)) { // (win_configured sees it grow)
			nameless.Gone(w);
			return;
		}
		if (nameless.Waits(v.group, !window_name(v.group, "").empty(), now_s())) {
			raise_cover();
			return;
		}
		app_create(v.group, v.client, w);
	}
	App &a = apps[v.group];
	a.gone_since = 0;
	mark(v.group, v.rect());
	if (!v.override_redirect) {
		front = None; // a new main window or dialog is on top of its group: raise it and give it the focus
		bring_front(v.group);
	}
	raise_cover();
}

static void win_mapped(Window w)
{
	XWindowAttributes at;
	if (w == cover || client_of(w) == own_client || steam_clients.count(client_of(w)) ||
	    !XGetWindowAttributes(dpy, w, &at) || at.c_class == InputOnly)
		return;
	if (is_steam_window(w)) {
		XID client = client_of(w);
		steam_clients.insert(client);
		for (auto it = wins.begin(); it != wins.end();) {
			if (it->second.client != client) {
				++it;
				continue;
			}
			win_free(it->second);
			it = wins.erase(it);
		}
		std::vector<Window> gone;
		for (auto &e : apps)
			if (e.second.client == client)
				gone.push_back(e.first);
		for (Window g : gone)
			app_destroy(g);
		DBG("client 0x%lx is Steam's: ignored\n", client);
		return;
	}
	Win &v = wins[w];
	v.client = client_of(w);
	v.override_redirect = at.override_redirect;
	v.depth = at.depth;
	v.x = at.x, v.y = at.y, v.w = at.width, v.h = at.height;
	if (!v.override_redirect) {
		// no window manager here: main windows fill the screen as in gamescope, dialogs are centered
		if (is_transient(w))
			XMoveWindow(dpy, w, std::max(0, (W - v.w) / 2), std::max(0, (H - v.h) / 2));
		else
			XMoveResizeWindow(dpy, w, 0, 0, W, H);
	}
	if (v.damage == None) {
		XCompositeRedirectWindow(dpy, w, CompositeRedirectAutomatic);
		v.damage = XDamageCreate(dpy, w, XDamageReportRawRectangles);
	}
	v.group = group_for(w, v);
	DBG("mapped 0x%lx %dx%d+%d+%d%s, group 0x%lx\n", w, v.w, v.h, v.x, v.y, v.override_redirect ? " (override-redirect)" : "",
	    v.group);
	win_shown(w);
}

static void win_gone(Window w)
{
	auto it = wins.find(w);
	if (it == wins.end())
		return;
	Win v = it->second;
	DBG("gone 0x%lx, group 0x%lx\n", w, v.group);
	win_free(v);
	wins.erase(it);
	nameless.Gone(w);
	mark(v.group, v.rect());
	Window more = None;
	for (auto &e : wins)
		if (e.second.group == v.group && (more == None || NothingToShow(wins[more].w, wins[more].h, wins[more].override_redirect)))
			more = e.first; // (one that has something to show, if there is)
	if (more == None && apps.count(v.group))
		apps[v.group].gone_since = now_s();
	else if (more != None && !apps.count(v.group))
		nameless.Next(more, now_s()); // (its main window never had a panel: Lead)
}

static void win_configured(const XConfigureEvent &c)
{
	auto it = wins.find(c.window);
	if (it == wins.end())
		return;
	Win &v = it->second;
	mark(v.group, v.rect());
	if (c.width != v.w || c.height != v.h) {
		if (v.pixmap != None)
			XFreePixmap(dpy, v.pixmap);
		v.pixmap = None;
	}
	const bool grown = NothingToShow(v.w, v.h, v.override_redirect) && !NothingToShow(c.width, c.height, v.override_redirect);
	v.x = c.x, v.y = c.y, v.w = c.width, v.h = c.height;
	mark(v.group, v.rect());
	if (grown)
		win_shown(c.window);
	if (c.window != cover && c.above != None)
		raise_cover(); // something went above it
}

// the group's windows inside r, bottom to top, on black (not cleared under a bottom window that covers r: a main
// window fills the screen, and clearing it cost a 3.7 MB memset a frame for a 1280x720 video, 2026-12-05)
static void composite(Window group, App &a, const Rect &r)
{
	auto clear = [&]() {
		for (int y = r.y0; y < r.y1; y++)
			memset(a.canvas.data() + ((size_t)y * W + r.x0) * 4, 0, (size_t)(r.x1 - r.x0) * 4);
	};
	std::vector<Window> ws = app_windows(group);
	if (ws.empty())
		clear();
	for (size_t i = 0; i < ws.size(); i++) {
		Window w = ws[i];
		Win &v = wins[w];
		Rect c = direct_shown(w) ? Rect() : r.cut(v.rect()); // drawn by direct_upload, not in X
		bool base = i == 0 && !c.empty() && c.x0 == r.x0 && c.y0 == r.y0 && c.x1 == r.x1 && c.y1 == r.y1;
		if (i == 0 && !base)
			clear();
		if (c.empty())
			continue;
		Shm &s = v.depth == 32 ? shm32 : shm24;
		if (!s.img) {
			if (base)
				clear();
			continue;
		}
		if (v.pixmap == None)
			v.pixmap = XCompositeNameWindowPixmap(dpy, w);
		int cw = c.x1 - c.x0, ch = c.y1 - c.y0;
		s.img->width = cw;
		s.img->height = ch;
		s.img->bytes_per_line = cw * 4;
		if (!XShmGetImage(dpy, v.pixmap, s.img, c.x0 - v.x, c.y0 - v.y, AllPlanes)) {
			if (base)
				clear();
			continue;
		}
		for (int y = 0; y < ch; y++)
			memcpy(a.canvas.data() + ((size_t)(c.y0 + y) * W + c.x0) * 4, s.img->data + (size_t)y * cw * 4,
			       (size_t)cw * 4);
	}
	const Rect hud = hud_rect(group).cut(r);
	if (!hud.empty()) // (where a direct window is, direct_upload draws both)
		HudOver(a.canvas.data(), W, hud_picture(), {hud.x0, hud.y0, hud.x1, hud.y1});
}

// Closes a group's windows. The app's last group ends the app (killed 5 s later if still there); another group's
// window without WM_DELETE_WINDOW is destroyed alone, not with its app.
static void close_app(Window group, App &a)
{
	bool last = true;
	for (auto &e : apps)
		last = last && (e.first == group || e.second.client != a.client || e.second.gone_since);
	for (Window w : app_windows(group)) {
		if (wins[w].override_redirect)
			continue;
		Atom *protos = nullptr;
		int n = 0;
		bool del = false;
		if (XGetWMProtocols(dpy, w, &protos, &n)) {
			for (int i = 0; i < n; i++)
				del = del || protos[i] == a_delete;
			XFree(protos);
		}
		if (del) {
			XEvent e{};
			e.xclient.type = ClientMessage;
			e.xclient.window = w;
			e.xclient.message_type = a_protocols;
			e.xclient.format = 32;
			e.xclient.data.l[0] = a_delete;
			e.xclient.data.l[1] = CurrentTime;
			XSendEvent(dpy, w, False, NoEventMask, &e);
		} else if (last) {
			XKillClient(dpy, w);
		} else {
			XDestroyWindow(dpy, w);
		}
	}
	XFlush(dpy);
	if (last)
		a.close_at = now_s() + 5;
}

int main()
{
	g_prog = "q1apps";
	g_debug = getenv("Q1A_DEBUG") && *getenv("Q1A_DEBUG") == '1';
	if (getenv("Q1A_WIDTH"))
		width_m = atof(getenv("Q1A_WIDTH"));
	if (getenv("Q1A_HZ"))
		min_dt = 1.0 / std::max(1, atoi(getenv("Q1A_HZ")));

	dpy = XOpenDisplay(nullptr);
	if (!dpy)
		die("cannot open the X display (DISPLAY)");
	XSetErrorHandler(on_x_error);
	int ev, err, maj = 0, min = 4;
	if (!XCompositeQueryExtension(dpy, &ev, &err) || !XCompositeQueryVersion(dpy, &maj, &min) || (maj == 0 && min < 2))
		die("no Composite 0.2 on the X server");
	if (!XDamageQueryExtension(dpy, &dmg_ev, &dmg_err))
		die("no DAMAGE extension on the X server");
	maj = 2, min = 0;
	if (!XFixesQueryExtension(dpy, &ev, &err) || !XFixesQueryVersion(dpy, &maj, &min) || maj < 2)
		die("no XFixes 2 on the X server");
	if (!XShmQueryExtension(dpy))
		die("no MIT-SHM on the X server");
	int xt_maj, xt_min;
	if (!XTestQueryExtension(dpy, &ev, &err, &xt_maj, &xt_min))
		die("no XTEST extension on the X server");
	root = DefaultRootWindow(dpy);
	W = DisplayWidth(dpy, DefaultScreen(dpy));
	H = DisplayHeight(dpy, DefaultScreen(dpy));
	client_mask = xcb_get_setup(XGetXCBConnection(dpy))->resource_id_mask;
	a_pid = XInternAtom(dpy, "_NET_WM_PID", False);
	a_net_name = XInternAtom(dpy, "_NET_WM_NAME", False);
	a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	a_icon = XInternAtom(dpy, "_NET_WM_ICON", False);
	a_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
	a_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	shm_init(shm24, 24);
	shm_init(shm32, 32);

	EVRInitError verr = VRInitError_None;
	VR_Init(&verr, VRApplication_Overlay);
	if (verr != VRInitError_None) {
		fprintf(stderr, "q1apps: VR_Init: %s\n", VR_GetVRInitErrorAsEnglishDescription(verr));
		return 1;
	}

	// the cover: the streamed screen shows it, not the apps; input goes through it to them
	XSetWindowAttributes sa{};
	sa.override_redirect = True;
	sa.background_pixel = BlackPixel(dpy, DefaultScreen(dpy));
	cover = XCreateWindow(dpy, root, 0, 0, W, H, 0, CopyFromParent, InputOutput, CopyFromParent,
	                      CWOverrideRedirect | CWBackPixel, &sa);
	own_client = client_of(cover);
	XserverRegion none = XFixesCreateRegion(dpy, nullptr, 0);
	XFixesSetWindowShapeRegion(dpy, cover, ShapeInput, 0, 0, none);
	XFixesDestroyRegion(dpy, none);
	XStoreName(dpy, cover, "q1apps");
	XMapRaised(dpy, cover);
	XFixesHideCursor(dpy, root);
	// an empty cursor: Remote Play draws the X cursor into the stream (XFixes' cursor image, hidden or not)
	{
		static char zero = 0;
		Pixmap pm = XCreateBitmapFromData(dpy, root, &zero, 1, 1);
		XColor black{};
		Cursor none = XCreatePixmapCursor(dpy, pm, pm, &black, &black, 0, 0);
		XDefineCursor(dpy, cover, none);
		XDefineCursor(dpy, root, none);
		XFreePixmap(dpy, pm);
	}
	unlink(SPECT_TRIGGER); // a session is looked for at once

	XGrabServer(dpy); // no window missed between the listing and the event selection
	XSelectInput(dpy, root, SubstructureNotifyMask);
	{
		Window r, p, *kids = nullptr;
		unsigned n = 0;
		if (XQueryTree(dpy, root, &r, &p, &kids, &n)) {
			for (unsigned i = 0; i < n; i++) {
				XWindowAttributes at;
				if (XGetWindowAttributes(dpy, kids[i], &at) && at.map_state == IsViewable)
					win_mapped(kids[i]);
			}
			XFree(kids);
		}
	}
	XUngrabServer(dpy);
	raise_cover();
	XFlush(dpy);
	fprintf(stderr, "q1apps: %dx%d, %zu app(s) at start\n", W, H, apps.size());

	direct_listen();
	if (!looked_page.Open())
		fprintf(stderr, "q1apps: %s: %s\n", AppFramesPath().c_str(), strerror(errno));
	XInput xi;
	xi.dpy = dpy;
	x_find_scratch(xi);
	int xfd = ConnectionNumber(dpy);
	bool seat = false; // the seat's devices, opened with the first app
	for (;;) {
		while (XPending(dpy)) {
			XEvent e;
			XNextEvent(dpy, &e);
			if (e.type == dmg_ev + XDamageNotify) {
				auto *d = (XDamageNotifyEvent *)&e;
				auto it = wins.find(d->drawable);
				if (it != wins.end()) {
					Win &v = it->second;
					mark(v.group, {v.x + d->area.x, v.y + d->area.y, v.x + d->area.x + d->area.width,
					                v.y + d->area.y + d->area.height});
					if (looked != None && v.group == looked && !direct_shown(d->drawable))
						looked_page.Frame((uint64_t)d->timestamp * 1000000); // the X server's clock, in ms
				}
				continue;
			}
			switch (e.type) {
			case MapNotify:
				if (e.xmap.event == root)
					win_mapped(e.xmap.window);
				break;
			case UnmapNotify:
				if (e.xunmap.event == root)
					win_gone(e.xunmap.window);
				break;
			case DestroyNotify:
				win_gone(e.xdestroywindow.window);
				steam_window_gone(e.xdestroywindow.window);
				break;
			case ReparentNotify:
				if (e.xreparent.parent != root)
					win_gone(e.xreparent.window);
				break;
			case ConfigureNotify:
				if (e.xconfigure.event == root)
					win_configured(e.xconfigure);
				break;
			default:
				break;
			}
		}

		double t = now_s();
		if (nameless.Any()) {
			std::vector<Window> waiting;
			for (auto &e : nameless.since)
				waiting.push_back(e.first);
			for (Window w : waiting)
				if (wins.count(w))
					win_shown(w);
				else
					nameless.Gone(w);
		}
		double due = 0; // when an app's changes held back by Q1A_HZ may go up
		std::vector<Window> done;
		for (auto &it : apps) {
			Window g = it.first;
			App &a = it.second;
			if (a.ov == k_ulOverlayHandleInvalid || (a.gone_since && t - a.gone_since > 2)) {
				done.push_back(g);
				continue;
			}
			VREvent_t ev;
			while (VROverlay()->PollNextOverlayEvent(a.ov, &ev, sizeof(ev))) {
				if (ev.eventType == VREvent_MouseMove && !xi.phys.pointer.laser_move()) {
					x_input_event(xi, ev, W, H); // a real mouse has the pointer: the laser moves nothing
					continue;
				}
				if (ev.eventType == VREvent_MouseMove || ev.eventType == VREvent_MouseButtonDown ||
				    ev.eventType == VREvent_FocusEnter || ev.eventType == VREvent_KeyboardCharInput)
					bring_front(g);
				if (ev.eventType == VREvent_MouseMove || ev.eventType == VREvent_MouseButtonDown ||
				    ev.eventType == VREvent_MouseButtonUp || ev.eventType == VREvent_ScrollDiscrete)
					spect_input(t);
				if (x_input_event(xi, ev, W, H))
					continue;
				if (ev.eventType == VREvent_OverlayClosed) {
					DBG("\"%s\" closed from the control bar\n", a.name.c_str());
					close_app(g, a);
				}
			}
			if (a.show_until && t >= a.show_next) { // a reused overlay: until the dashboard shows it (app_create)
				if (VROverlay()->IsActiveDashboardOverlay(a.ov) || t > a.show_until)
					a.show_until = 0;
				else {
					menuhold_wake();
					VROverlay()->ShowDashboard(a.key.c_str());
					a.show_next = t + 0.5;
				}
			}
			if (a.close_at && t > a.close_at && !a.gone_since) {
				Window m = main_window(g);
				if (m)
					XKillClient(dpy, m);
				a.close_at = 0;
			}
			// The app the dashboard has just shown takes the front; after that only pointing or typing at an app does.
			// Raised for as long as it was visible, two visible overlays (one floating, or left shown under the
			// keyboard) took the focus from each other every loop: Chromium's text fields kept losing it, 27 changes
			// a second while typing (2026-12-12, user; X focus polled on :1).
			bool visible = VROverlay()->IsOverlayVisible(a.ov);
			if (visible && !a.was_visible) {
				bring_front(g);
				xi.phys.take();
			}
			if (visible != a.was_visible)
				DBG("\"%s\": %s\n", a.name.c_str(), visible ? "visible" : "hidden");
			a.was_visible = visible;
			if (t - a.last_check > 2) { // the main window's title and icon come and change after it maps
				a.last_check = t;
				Window m = main_window(g);
				if (m) {
					std::string n = window_name(m);
					if (n != a.name) {
						a.name = n;
						VROverlay()->SetOverlayName(a.ov, n.c_str());
					}
					if (!a.icon)
						a.icon = set_icon(a, m);
				}
			}
			// Changes that come sooner than min_dt after the last upload wait for exactly that time (the loop's
			// timeout below), not for the next X event: a 60 fps video's frames, each a little under 1/60 s after
			// the last upload, otherwise waited for the next frame, so only 43 of Chromium's 58 frames a second
			// reached the overlay (2026-12-05, YouTube 1080p60, ftrace of both processes).
			bool want = (!a.dirty.empty() || !a.ddirty.empty()) && visible;
			if (want && t - a.last_upload < min_dt) {
				if (!due || a.last_upload + min_dt < due)
					due = a.last_upload + min_dt;
			} else if (want) {
				Rect r = a.dirty, all = a.dirty;
				all.add(a.ddirty);
				a.dirty = a.ddirty = Rect();
				bool changed = false, passed = false, passes = direct_passes(g);
				if (a.passed && !passes) // the overlay showed a window's own image: ours is stale, all of it
					r = all = {0, 0, W, H};
				if (!r.empty() && !passes) {
					composite(g, a, r);
					changed = upload(gfx, a.surf, a.canvas.data(), W * 4, r.y0, r.y1);
				}
				// after the X windows' rows, which hold black where they are: upload() sends whole rows of r (the full
				// width), so the direct frames are redrawn over all of those rows
				if (!r.empty() && !passes)
					all.add({0, r.y0, W, r.y1});
				if (direct_upload(g, a, all, &passed) && !passed)
					changed = true;
				a.passed = passed;
				if (changed) {
					VRVulkanTextureData_t vk;
					Texture_t tex = surface_texture(gfx, a.surf, vk);
					VROverlay()->SetOverlayTexture(a.ov, &tex);
				}
				a.last_upload = t;
			}
		}
		for (Window g : done)
			app_destroy(g);
		{ // the window that is looked at: the one in front, else the first that is there
			Window g = None;
			for (auto &it : apps)
				if (it.second.was_visible && it.second.ov != k_ulOverlayHandleInvalid && !it.second.gone_since && (g == None || it.first == front))
					g = it.first;
			hud_poll(g);
		}
		// real mice and keyboards go to the app in front (the one the laser was on last, or shown last)
		if (!seat && !apps.empty())
			seat = xi.phys.open_seat() || true;
		if (seat) {
			auto f = apps.find(front);
			bool there = f != apps.end() && f->second.ov != k_ulOverlayHandleInvalid && f->second.was_visible;
			if (xi.phys.dispatch(dpy, W, H, xi.laser_x, xi.laser_y, there ? f->second.ov : k_ulOverlayHandleInvalid, there))
				spect_input(t);
		}
		for (auto &p : parked) { // nobody reads a parked overlay's events
			VREvent_t ev;
			while (VROverlay()->PollNextOverlayEvent(p.ov, &ev, sizeof(ev))) {
			}
		}
		spect_poll(t);

		// Parked overlays only while other apps are open: 5 s after the last app went (a quick reopen keeps the
		// process), q1apps exits and systemd starts it again (Restart=always). SteamVR then destroys its overlays itself
		// ("because that process disconnected"), the one way that does not leave vrcompositor 2.19.3 a pointer to a
		// freed texture (docs/streaming.md, "The crash at a stream's end", 2026-12-12); SteamVR lists nothing left
		// open. The new process takes the windows already mapped (above), so an app opened meanwhile is not lost.
		static double idle_since;
		if (parked.empty() || !apps.empty() || !directs.empty() || spect.on)
			idle_since = 0;
		else if (!idle_since)
			idle_since = t;
		else if (t - idle_since > 5) {
			fprintf(stderr, "q1apps: no app left, %zu parked overlays: exiting so that SteamVR destroys them\n",
			        parked.size());
			VR_Shutdown();
			return 0;
		}

		VREvent_t ev;
		while (VRSystem()->PollNextEvent(&ev, sizeof(ev)))
			if (ev.eventType == VREvent_Quit) {
				VRSystem()->AcknowledgeQuit_Exiting();
				VR_Shutdown();
				return 1;
			}

		// 60 rounds a second while an app or a Remote Play session needs its input and uploads; else 2: each round
		// polls SteamVR through vrclient's IPC, whose atomics the kernel emulates (docs/performance.md, 2026-11-30),
		// ~1.1 ms of CPU a round with nothing open (2026-12-05: 2.8 % of a core at 60 rounds, 1.2 % at 10). With no app
		// a round only drains SteamVR's events (a quit, the parked overlays') and looks for a Remote Play session once
		// a second; X events, which open apps, still wake the loop at once.
		std::vector<pollfd> p;
		p.push_back({xfd, POLLIN, 0});
		if (lsock >= 0)
			p.push_back({lsock, POLLIN, 0});
		if (seat && !apps.empty())
			p.push_back({xi.phys.fd(), POLLIN, 0});
		for (auto &it : directs)
			p.push_back({it.first, POLLIN, 0});
		double wait = !apps.empty() || spect.on ? 0.016 : nameless.Any() ? 0.05 : 0.5;
		if (due)
			wait = std::max(0.0, std::min(wait, due - now_s()));
		timespec ts = {(time_t)wait, (long)((wait - (time_t)wait) * 1e9)};
		if (ppoll(p.data(), p.size(), &ts, nullptr) > 0) {
			double tp = now_s();
			for (size_t i = 1; i < p.size(); i++)
				if (p[i].revents && p[i].fd == lsock)
					direct_accept();
				else if (p[i].revents && directs.count(p[i].fd))
					direct_read(p[i].fd, tp);
		}
	}
}
