// quest1_ovr: LibOVRRTImpl64_1.dll and LibOVRRTImpl32_1.dll, which Meta's own signed LibOVRRT64_1.dll and LibOVRRT32_1.dll pass every call on to
// (docs/meta-pc-games.md): the part of Meta's PC software that a VR game talks to, answered by SteamVR. So a PC game from Meta's store that one owns
// can be played where Meta's software does not exist. One session, Direct3D 11.
//
// It says nothing about who owns a game: that is asked through another library (quest1_ovrplatform.c).
// SteamVR's own library is loaded directly (Proton lays it at C:\vrclient); its tables of plain functions ("FnTable:") spare us C++.
#define COBJMACROS
#define INITGUID
#include <winsock2.h>
#include <windows.h>
#include <d3d11.h>
#include <stdarg.h>
#include <stdio.h>
#include "quest1_ovr_math.h"
#include "../steamvr-quest1/quest1_hmd_pose.h"

#define OVR __declspec(dllexport)
#define DEVICES 64

// ---- SteamVR (IVRSystem_026, IVRCompositor_029, IVRChaperone_004, IVROverlay_028: the numbers are places in their lists)

typedef struct { vrMatrix pose; ovrVector3f move, turn; int32_t result; BOOLEAN valid, connected; } vrPose;
typedef struct { uint32_t packet; uint64_t pressed, touched; ovrVector2f axis[5]; } vrState;
typedef struct { float m[4][4]; } vrProjection;
typedef struct { void *handle; int32_t type, space; } vrTexture;
typedef struct { vrTexture t; vrMatrix pose; } vrTexturePose;
_Static_assert(sizeof(vrPose) == 80 && sizeof(vrState) == 64 && sizeof(vrTexturePose) == BITS(64, 60), "");
#ifdef _WIN64
#define VRT
#define CORE
#define VRCLIENT "C:\\vrclient\\bin\\vrclient_x64.dll"
#else
#define VRT __stdcall // the tables of plain functions
#define CORE __thiscall // the core is an object of C++
#define VRCLIENT "C:\\vrclient\\bin\\vrclient.dll"
#endif

static void **sys, **comp, **room, **flat, ***core;
enum { S_SIZE = 0, S_SEES = 1, S_EYE = 5, S_POSES = 12, S_ROLE = 18, S_CONNECTED = 21, S_FLOAT = 23, S_EVENT = 30, S_STATE = 37, S_PULSE = 39, S_INPUT = 42, S_QUIT = 47 };
enum { C_SPACE = 0, C_WAIT = 2, C_SUBMIT = 6, C_CAN_DRAW = 26 };
enum { R_SIZE = 1, R_RECT = 2, R_VISIBLE = 6, R_FORCE = 7, R_ZERO = 8 };
enum { O_MAKE = 1, O_END = 3, O_FLAG = 11, O_ORDER = 20, O_WIDTH = 22, O_PART = 30, O_PLACE = 33, O_ON_DEVICE = 35, O_SHOW = 43, O_HIDE = 44, O_TEXTURE = 60 };
#define CALL(table, n, type) ((type)(table)[n])

//! For whoever looks why a game does not run: Proton's own log has it (PROTON_LOG=1)
static void note(const char *f, ...)
{
	char line[256] = "Meta PC games: ";
	const size_t n = strlen(line);
	va_list a;
	va_start(a, f);
	vsnprintf(line + n, sizeof(line) - n, f, a);
	va_end(a);
	OutputDebugStringA(line);
}
#define ONCE(...) do { static LONG said; if (!InterlockedExchange(&said, 1)) note(__VA_ARGS__); } while (0)

static BOOL steamvr(void)
{
	if (sys)
		return TRUE;
	HMODULE m = LoadLibraryA(VRCLIENT);
	void *(*factory)(const char *, int *) = m ? (void *(*)(const char *, int *))(void *)GetProcAddress(m, "VRClientCoreFactory") : NULL;
	int e = 0;
	void ***c = factory ? factory("IVRClientCore_003", &e) : NULL;
	if (!c) {
		note("SteamVR's library: %s, error %d", m ? "no core in it" : "not there", e);
		return FALSE;
	}
	e = ((int (CORE *)(void *, int, const char *))(*c)[0])(c, 1, NULL); // a scene
	if (e) {
		note("SteamVR does not begin: %d", e);
		return FALSE;
	}
	void *(CORE *get)(void *, const char *, int *) = (void *(CORE *)(void *, const char *, int *))(*c)[3];
	void **s = get(c, "FnTable:IVRSystem_026", &e);
	comp = get(c, "FnTable:IVRCompositor_029", &e);
	room = get(c, "FnTable:IVRChaperone_004", &e);
	flat = get(c, "FnTable:IVROverlay_028", &e);
	if (!s || !comp) {
		note("SteamVR is another version: %p %p, %d", (void *)s, (void *)comp, e);
		((void (CORE *)(void *))(*c)[1])(c);
		return FALSE;
	}
	sys = s, core = c;
	// A game asks by this name whether a headset is there (ovr_Detect), without a word to the library: with none it stays on the flat screen
	static HANDLE there;
	if (!there)
		there = CreateEventA(NULL, TRUE, TRUE, "OculusHMDConnected");
	note("SteamVR is there");
	return TRUE;
}

// ---- the session

struct chain {
	struct chain *next;
	ovrTextureSwapChainDesc desc;
	ID3D11Texture2D *texture[3];
	int length, index, done; //!< done: the last one that was handed over
	int fresh;               //!< handed over since a menu last took it
};
static struct session {
	int made, floor, waited, visible, quit;
	double wait_time, frame;
	double period, age; //!< from one picture of the game's to the next; from the head it was given to the picture it drew for it
	struct { double at; ovrPosef head; } given[8];
	unsigned gave;
	vrPose pose[DEVICES];
	float shake[2];
	uint8_t push[2][256]; //!< the newer way: strengths, 320 a second
	int push_count[2];
	double push_from[2];
	double shake_end[2]; //!< Meta's runtime stops a vibration by itself after 2.5 s
	ovrPosef origin;
} me = {.origin = {{0, 0, 0, 1}, {0, 0, 0}}};
static struct chain *chains;
#define MENUS 15
static struct menu { uint64_t handle; int shown; struct chain *texture; int index; } menus[MENUS]; // one for each flat layer, in the game's order
static CRITICAL_SECTION lock;
static ovrErrorInfo last_error;
static int minor_version;

static ovrResult fail(ovrResult r, const char *why)
{
	last_error.result = r;
	snprintf(last_error.text, sizeof(last_error.text), "%s", why);
	note("%d: %s", r, why);
	return r;
}

OVR double ovr_GetTimeInSeconds(void)
{
	static LARGE_INTEGER unit;
	LARGE_INTEGER now;
	if (!unit.QuadPart)
		QueryPerformanceFrequency(&unit);
	QueryPerformanceCounter(&now);
	return (double)now.QuadPart / (double)unit.QuadPart;
}

OVR ovrResult ovr_Initialize(const ovrInitParams *p)
{
	minor_version = p && p->flags & 4 ? (int)p->minor : 0;
	note("a game made with version 1.%d", minor_version);
	if (!steamvr())
		return fail(ovrError_ServiceError, "SteamVR is not running");
	int e = 0;
	const float rate = CALL(sys, S_FLOAT, float (VRT *)(uint32_t, int, int *))(0, 2002, &e);
	me.frame = rate >= 30 && rate <= 200 ? 1 / (double)rate : 1 / 72.;
	return ovrSuccess;
}
// SteamVR is left here, while its threads still live: left to the end of the program, its library waits for ever for threads that Windows has ended,
// and Steam believes that the game still runs. A game may begin anew afterwards
OVR void ovr_Shutdown(void)
{
	if (!core)
		return;
	void ***c = core;
	me.made = me.waited = 0;
	sys = comp = room = flat = NULL, core = NULL;
	memset(menus, 0, sizeof(menus)); // SteamVR takes them down itself
	((void (CORE *)(void *))(*c)[1])(c);
	note("SteamVR is left");
}
OVR void ovr_GetLastErrorInfo(ovrErrorInfo *e) { if (e) *e = last_error; }
OVR const char *ovr_GetVersionString(void) { return "1.43.0 (quest1_ovr)"; }
OVR int ovr_TraceMessage(int level, const char *m) { (void)level; note("the game: %s", m ? m : ""); return m ? (int)strlen(m) : 0; }
OVR ovrResult ovr_IdentifyClient(const char *who) { note("%s", who ? who : ""); return ovrSuccess; }

static ovrFovPort eye_fov(int eye)
{
	vrProjection p = {{{1, 0, 0, 0}, {0, 1, 0, 0}}};
	if (sys)
		p = CALL(sys, S_SEES, vrProjection (VRT *)(int, float, float))(eye, .1f, 100);
	return fov_of(p.m);
}

OVR ovrHmdDesc ovr_GetHmdDesc(void *s)
{
	(void)s;
	ovrHmdDesc d = {.type = 14, .product = "Oculus Rift CV1", .maker = "Oculus VR", .vendor = 0x2833, .product_id = 0x31, .serial = "QUEST1",
	                .tracking_caps = 0x70, .tracking_caps_default = 0x70, .refresh = (float)(me.frame > 0 ? 1 / me.frame : 72)};
	uint32_t w = 1440, h = 1600;
	if (sys)
		CALL(sys, S_SIZE, void (VRT *)(uint32_t *, uint32_t *))(&w, &h);
	d.resolution = (ovrSizei){(int)w * 2, (int)h};
	for (int i = 0; i < 2; i++)
		d.fov[i] = d.fov_most[i] = eye_fov(i);
	return d;
}

OVR ovrResult ovr_Create(void **s, char *luid)
{
	if (!s)
		return ovrError_InvalidParameter;
	*s = NULL;
	if (!sys)
		return fail(ovrError_NotInitialized, "ovr_Create before ovr_Initialize");
	if (luid) { // the adapter to draw with: the first one
		memset(luid, 0, 8);
		HMODULE m = LoadLibraryA("dxgi.dll");
		HRESULT (WINAPI *make)(REFIID, void **) = m ? (HRESULT (WINAPI *)(REFIID, void **))(void *)GetProcAddress(m, "CreateDXGIFactory1") : NULL;
		IDXGIFactory1 *f = NULL;
		IDXGIAdapter *a = NULL;
		DXGI_ADAPTER_DESC d;
		if (make && SUCCEEDED(make(&IID_IDXGIFactory1, (void **)&f)) && SUCCEEDED(IDXGIFactory1_EnumAdapters(f, 0, &a)) && SUCCEEDED(IDXGIAdapter_GetDesc(a, &d)))
			memcpy(luid, &d.AdapterLuid, 8);
		if (a)
			IDXGIAdapter_Release(a);
		if (f)
			IDXGIFactory1_Release(f);
	}
	me.made = me.visible = 1, me.quit = 0;
	CALL(comp, C_SPACE, void (VRT *)(int))(me.floor);
	*s = &me;
	return ovrSuccess;
}
OVR void ovr_Destroy(void *s) { (void)s; me.made = 0; }

static void events(void)
{
	char e[128];
	while (CALL(sys, S_EVENT, BOOLEAN (VRT *)(void *, uint32_t))(e, 64))
		if (*(int32_t *)(void *)e == 700) // SteamVR wants the game to end
			CALL(sys, S_QUIT, void (VRT *)(void))(), me.quit = 1;
}

OVR ovrResult ovr_GetSessionStatus(void *s, char *o)
{
	if (s != &me || !o || !sys)
		return ovrError_InvalidSession;
	events();
	// IsVisible, HmdPresent, HmdMounted, DisplayLost, ShouldQuit, ShouldRecenter; later versions: HasInputFocus, OverlayPresent
	const char v[8] = {(char)me.visible, 1, 1, 0, (char)me.quit, 0, CALL(sys, S_INPUT, BOOLEAN (VRT *)(void))() ? 1 : 0, 0};
	memcpy(o, v, minor_version >= 20 ? 8 : 6);
	return ovrSuccess;
}

// ---- where the head and the hands are

static void pulse(int hand, float strength)
{
	const uint32_t d = CALL(sys, S_ROLE, uint32_t (VRT *)(int))(hand + 1);
	if (d < DEVICES)
		CALL(sys, S_PULSE, void (VRT *)(uint32_t, uint32_t, unsigned short))(d, 0, (unsigned short)(strength * 3500));
}

// SteamVR has the head where it is for the picture that it makes next, without its speed: a game's picture is seen much later than that, the later
// the slower the game is. SteamVR turns it by what the head did since, and it ends before the view does: black on the side that one turns to.
// The headset's driver writes the head's speed 250 times a second as long as somebody reads it (quest1_hmd_pose.h), so the game is given the head
// as it will be when the picture is seen.
#define AHEAD_MOST .1 //!< s: nobody's head goes on evenly for longer
#define AHEAD_WAY .05 //!< s: the picture is turned to where the head is in the end, but not moved, so a wrong guess of the way is seen
static int head_now(struct q1_hmd_pose *out)
{
	static struct q1_hmd_pose *page;
	static double tried;
	static uint32_t last;
	static double last_at;
	const double now = ovr_GetTimeInSeconds();
	if (!page) {
		if (tried && now - tried < 1)
			return 0;
		tried = now;
		const HANDLE f = CreateFileA("Z:" Q1_HMD_POSE_PATH, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
		if (f == INVALID_HANDLE_VALUE)
			return 0;
		const HANDLE m = CreateFileMappingA(f, NULL, PAGE_READWRITE, 0, sizeof(*page), NULL);
		page = m ? MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, sizeof(*page)) : NULL;
		if (m)
			CloseHandle(m);
		CloseHandle(f);
		if (!page)
			return 0;
	}
	// "read just now", in the driver's own clock, which Windows' need not be. Not reader_ns: that one also says that a stream runs
	__atomic_store_n(&page->layer_ns, __atomic_load_n(&page->publish_ns, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
	for (int i = 0; i < 8; i++) {
		const uint32_t seq = __atomic_load_n(&page->seq, __ATOMIC_ACQUIRE);
		memcpy(out, page, sizeof(*out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (seq & 1 || __atomic_load_n(&page->seq, __ATOMIC_RELAXED) != seq)
			continue;
		if (seq != last)
			last = seq, last_at = now;
		return out->valid && now - last_at < .03; // else the driver writes no more
	}
	return 0;
}

//! The head in `t` seconds, in the room that the game uses. 0: not known, it stays as SteamVR has it
static int head_in(double t, vrMatrix *out)
{
	struct q1_hmd_pose h;
	vrPose now;
	if (!head_now(&h))
		return 0;
	CALL(sys, S_POSES, void (VRT *)(int, float, vrPose *, uint32_t))(me.floor, 0, &now, 1);
	if (!now.valid)
		return 0;
	// The driver's room is not SteamVR's: turned about the vertical, its floor elsewhere. So only what the head itself feels is taken from it
	const ovrPosef head = pose_of(&now.pose), none = {{0, 0, 0, 1}, {0, 0, 0}};
	const ovrPosef from_driver = undone((ovrPosef){{(float)h.q[1], (float)h.q[2], (float)h.q[3], (float)h.q[0]}, none.p}), to_room = {head.q, none.p};
	const ovrVector3f up = {0, 1, 0}, a = turned(from_driver.q, up), b = turned(undone(to_room).q, up);
	if (a.x * b.x + a.y * b.y + a.z * b.z < .9f) {
		ONCE("the head's speed is another head's: not used");
		return 0;
	}
	const ovrVector3f turn = {(float)h.ang[0], (float)h.ang[1], (float)h.ang[2]}, move = {(float)h.vel[0], (float)h.vel[1], (float)h.vel[2]};
	t = t < 0 ? 0 : t > AHEAD_MOST ? AHEAD_MOST : t;
	*out = matrix_of(ahead(head, turn, turned(to_room.q, turned(from_driver.q, move)), (float)t, (float)(t < AHEAD_WAY ? t : AHEAD_WAY)));
	return 1;
}

//! From now to the middle of the time that the picture is seen for, which the game begins now
static double until_seen(void) { return me.age + me.period / 2 + 1.5 * me.frame; }

//! Which of the heads given to the game this picture is drawn for: the nearest, as a head that lies still gives the same one again and again. -1: none
static int given_for(ovrPosef head)
{
	int best = -1;
	float least = 1e-4f;
	for (int i = 0; i < 8; i++) {
		const float off = apart(me.given[i].head, head);
		if (me.given[i].at && (off < least || (off == least && best >= 0 && me.given[i].at > me.given[best].at)))
			best = i, least = off;
	}
	return best;
}

//! How long ago the game was given the head that this picture is drawn for
static void learn_age(ovrPosef head)
{
	const int i = given_for(head);
	const double age = i < 0 ? 1 : ovr_GetTimeInSeconds() - me.given[i].at;
	if (age < .25)
		me.age += (age - me.age) * .1;
}

static void wait_frame(void)
{
	const double before = me.wait_time;
	const int e = CALL(comp, C_WAIT, int (VRT *)(vrPose *, uint32_t, vrPose *, uint32_t))(me.pose, DEVICES, NULL, 0);
	me.visible = e == 0;
	me.waited = 1;
	me.wait_time = ovr_GetTimeInSeconds();
	if (before && me.wait_time - before < .25)
		me.period += (me.wait_time - before - me.period) * .1;
	if (me.pose[0].valid) {
		head_in(until_seen(), &me.pose[0].pose);
		const unsigned k = me.gave++ % 8;
		me.given[k].at = me.wait_time, me.given[k].head = pose_of(&me.pose[0].pose);
	}
	for (int i = 0; i < 2; i++)
		if (me.shake[i] > 0 && me.wait_time < me.shake_end[i])
			pulse(i, me.shake[i]);
	for (int i = 0; i < 2; i++)
		if (me.push_count[i]) { // of a pushed row: the strongest that falls into this frame
			const int from = (int)((me.wait_time - me.push_from[i]) * 320), to = from + (int)(me.frame * 320) + 1;
			int most = 0;
			for (int k = max(from, 0); k < to && k < me.push_count[i]; k++)
				most = max(most, me.push[i][k]);
			if (most)
				pulse(i, (float)most / 255);
			if (from >= me.push_count[i])
				me.push_count[i] = 0;
		}
}

static double shown_at(void) { return me.wait_time + 2 * me.frame; }

OVR double ovr_GetPredictedDisplayTime(void *s, long long frame) { (void)s, (void)frame; return me.waited ? shown_at() : ovr_GetTimeInSeconds() + 2 * me.frame; }
OVR ovrResult ovr_SetTrackingOriginType(void *s, int origin)
{
	(void)s;
	me.floor = origin == 1;
	if (comp)
		CALL(comp, C_SPACE, void (VRT *)(int))(me.floor);
	return ovrSuccess;
}
OVR int ovr_GetTrackingOriginType(void *s) { (void)s; return me.floor; }
OVR ovrResult ovr_RecenterTrackingOrigin(void *s)
{
	(void)s;
	if (room)
		CALL(room, R_ZERO, void (VRT *)(int))(me.floor);
	return ovrSuccess;
}
OVR ovrResult ovr_SpecifyTrackingOrigin(void *s, ovrPosef p) { (void)s, (void)p; ONCE("SpecifyTrackingOrigin: left out"); return ovrSuccess; }
// a service and a headset are there (two flags and six spare bytes)
OVR uint64_t ovr_Detect(int ms) { (void)ms; return 0x0101; }
OVR void ovr_ClearShouldRecenterFlag(void *s) { (void)s; }

static ovrPoseStatef state_of(const vrPose *p, double time)
{
	ovrPoseStatef r = {.pose = {{0, 0, 0, 1}, {0, 0, 0}}, .time = time};
	if (p->valid)
		r.pose = pose_of(&p->pose), r.move = p->move, r.turn = p->turn;
	return r;
}

OVR ovrTrackingState ovr_GetTrackingState(void *s, double at, ovrBool latency)
{
	(void)s, (void)latency;
	ovrTrackingState r = {.origin = me.origin};
	r.head.pose.q.w = r.hand[0].pose.q.w = r.hand[1].pose.q.w = 1;
	if (!sys)
		return r;
	if (!me.waited)
		wait_frame();
	const double now = ovr_GetTimeInSeconds();
	vrPose fresh[DEVICES];
	const vrPose *p = me.pose;
	// for the picture that is being made: the very place that SteamVR counts with. For any other time it is asked
	if (fabs(at - shown_at()) > me.frame) {
		const double ahead_by = at > now ? at - now : 0;
		CALL(sys, S_POSES, void (VRT *)(int, float, vrPose *, uint32_t))(me.floor, (float)(ahead_by < .1 ? ahead_by : .1), fresh, DEVICES);
		p = fresh;
		if (fresh[0].valid)
			head_in(ahead_by, &fresh[0].pose);
	}
	r.head = state_of(&p[0], at > 0 ? at : now);
	r.status = p[0].valid ? ovrStatus_There : 0;
	for (int i = 0; i < 2; i++) {
		const uint32_t d = CALL(sys, S_ROLE, uint32_t (VRT *)(int))(i + 1);
		if (d < DEVICES)
			r.hand[i] = state_of(&p[d], r.head.time), r.hand_status[i] = p[d].valid ? ovrStatus_There : 0;
	}
	return r;
}
OVR ovrTrackingState ovr_GetTrackingStateWithSensorData(void *s, double at, ovrBool latency, void *data) { (void)data; return ovr_GetTrackingState(s, at, latency); }
OVR ovrResult ovr_GetDevicePoses(void *s, const int *which, int n, double at, ovrPoseStatef *out)
{
	const ovrTrackingState t = ovr_GetTrackingState(s, at, 0);
	for (int i = 0; i < n; i++)
		out[i] = which[i] == 2 ? t.hand[0] : which[i] == 4 ? t.hand[1] : t.head;
	return ovrSuccess;
}
OVR unsigned ovr_GetTrackerCount(void *s) { (void)s; return 2; }
OVR ovrTrackerDesc ovr_GetTrackerDesc(void *s, unsigned i) { (void)s, (void)i; return (ovrTrackerDesc){1.745f, 1.222f, .4f, 2.5f}; }
OVR ovrTrackerPose ovr_GetTrackerPose(void *s, unsigned i)
{
	(void)s;
	const ovrPosef p = {{0, 1, 0, 0}, {i ? 1.f : -1.f, me.floor ? 1.5f : 0, -2}};
	return (ovrTrackerPose){.flags = 0x24, .pose = p, .level = p};
}
OVR unsigned ovr_GetTrackingCaps(void *s) { (void)s; return 0x70; }
OVR ovrResult ovr_ConfigureTracking(void *s, unsigned want, unsigned need) { (void)s, (void)want, (void)need; return ovrSuccess; }
OVR unsigned ovr_GetEnabledCaps(void *s) { (void)s; return 0; }
OVR ovrResult ovr_SetEnabledCaps(void *s, unsigned caps) { (void)s, (void)caps; return ovrSuccess; }

// ---- the controllers

OVR unsigned ovr_GetConnectedControllerTypes(void *s)
{
	(void)s;
	unsigned r = 0;
	for (int i = 0; sys && i < 2; i++) {
		const uint32_t d = CALL(sys, S_ROLE, uint32_t (VRT *)(int))(i + 1);
		if (d < DEVICES && CALL(sys, S_CONNECTED, BOOLEAN (VRT *)(uint32_t))(d))
			r |= 1u << i;
	}
	return r;
}

OVR ovrResult ovr_GetInputState(void *s, unsigned type, ovrInputState *out)
{
	if (s != &me || !out || !sys)
		return ovrError_InvalidSession;
	ovrInputState r = {.time = ovr_GetTimeInSeconds()};
	const unsigned there = ovr_GetConnectedControllerTypes(s) & type;
	for (int i = 0; i < 2; i++) {
		vrState v = {0};
		if (!(there >> i & 1) || !CALL(sys, S_STATE, BOOLEAN (VRT *)(uint32_t, vrState *, uint32_t))(CALL(sys, S_ROLE, uint32_t (VRT *)(int))(i + 1), &v, sizeof(v)))
			continue;
		const float grip = v.axis[2].x > 0 ? v.axis[2].x : (float)(v.pressed >> VR_GRIP & 1);
		buttons_of(i, v.pressed, v.touched, v.axis[1].x, &r.buttons, &r.touches);
		r.index[i] = r.index_plain[i] = r.index_raw[i] = v.axis[1].x;
		r.grip[i] = r.grip_plain[i] = r.grip_raw[i] = grip;
		r.stick_plain[i] = r.stick_raw[i] = v.axis[0];
		r.stick[i] = (ovrVector2f){past(v.axis[0].x, .15f), past(v.axis[0].y, .15f)};
	}
	r.type = there;
	memcpy(out, &r, minor_version >= 11 ? sizeof(r) : minor_version >= 7 ? OVR_INPUT_1_7 : OVR_INPUT_1_3);
	return there ? ovrSuccess : ovrSuccess_DeviceUnavailable;
}

OVR ovrTouchHapticsDesc ovr_GetTouchHapticsDesc(void *s, unsigned type) { (void)s, (void)type; return (ovrTouchHapticsDesc){320, 1, 5, 1, 256, 20}; }
OVR ovrResult ovr_SetControllerVibration(void *s, unsigned type, float frequency, float strength)
{
	(void)s;
	for (int i = 0; i < 2; i++)
		if (type >> i & 1)
			me.shake[i] = frequency > 0 ? strength < 0 ? 0 : strength > 1 ? 1 : strength : 0, me.shake_end[i] = ovr_GetTimeInSeconds() + 2.5;
	return ovrSuccess;
}
OVR ovrResult ovr_SubmitControllerVibration(void *s, unsigned type, const ovrHapticsBuffer *b)
{
	(void)s;
	if (!b || !b->samples || b->count < 1 || !sys)
		return ovrSuccess;
	const double now = ovr_GetTimeInSeconds();
	for (int i = 0; i < 2; i++) {
		if (!(type >> i & 1))
			continue;
		const int gone = (int)((now - me.push_from[i]) * 320), left = me.push_count[i] > gone ? me.push_count[i] - gone : 0; // what is not played yet goes first
		memmove(me.push[i], me.push[i] + (left ? gone : 0), (size_t)left);
		const int more = min(b->count, 256 - left);
		memcpy(me.push[i] + left, b->samples, (size_t)more);
		me.push_from[i] = now, me.push_count[i] = left + more;
	}
	return ovrSuccess;
}
OVR ovrResult ovr_GetControllerVibrationState(void *s, unsigned type, ovrHapticsPlaybackState *o)
{
	(void)s;
	const int i = type >> 1 & 1, gone = (int)((ovr_GetTimeInSeconds() - me.push_from[i]) * 320), left = me.push_count[i] > gone ? me.push_count[i] - gone : 0;
	if (o)
		*o = (ovrHapticsPlaybackState){256 - left, left};
	return ovrSuccess;
}

// ---- the room

OVR ovrResult ovr_TestBoundary(void *s, int device, int type, ovrBoundaryTestResult *o)
{
	(void)s, (void)device, (void)type;
	if (o)
		*o = (ovrBoundaryTestResult){.distance = 10};
	return ovrSuccess;
}
OVR ovrResult ovr_TestBoundaryPoint(void *s, const ovrVector3f *p, int type, ovrBoundaryTestResult *o) { (void)p; return ovr_TestBoundary(s, 0, type, o); }
OVR ovrResult ovr_SetBoundaryLookAndFeel(void *s, const void *l) { (void)s, (void)l; return ovrSuccess; }
OVR ovrResult ovr_ResetBoundaryLookAndFeel(void *s) { (void)s; return ovrSuccess; }
OVR ovrResult ovr_GetBoundaryGeometry(void *s, int type, ovrVector3f *o, int *n)
{
	(void)s, (void)type;
	ovrVector3f c[4];
	const BOOL is = room && CALL(room, R_RECT, BOOLEAN (VRT *)(ovrVector3f *))(c);
	if (n)
		*n = is ? 4 : 0;
	if (is && o)
		memcpy(o, c, sizeof(c));
	return is ? ovrSuccess : ovrSuccess_BoundaryInvalid;
}
OVR ovrResult ovr_GetBoundaryDimensions(void *s, int type, ovrVector3f *o)
{
	(void)s, (void)type;
	float x = 0, z = 0;
	const BOOL is = room && CALL(room, R_SIZE, BOOLEAN (VRT *)(float *, float *))(&x, &z);
	if (o)
		*o = (ovrVector3f){x, 0, z};
	return is ? ovrSuccess : ovrSuccess_BoundaryInvalid;
}
OVR ovrResult ovr_GetBoundaryVisible(void *s, ovrBool *o) { (void)s; if (o) *o = room && CALL(room, R_VISIBLE, BOOLEAN (VRT *)(void))(); return ovrSuccess; }
OVR ovrResult ovr_RequestBoundaryVisible(void *s, ovrBool on) { (void)s; if (room) CALL(room, R_FORCE, void (VRT *)(BOOLEAN))(on != 0); return ovrSuccess; }

// ---- pictures

static DXGI_FORMAT format_of(int f, BOOL typeless)
{
	static const DXGI_FORMAT is[] = {DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_B5G6R5_UNORM, DXGI_FORMAT_B5G5R5A1_UNORM, DXGI_FORMAT_B4G4R4A4_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM,
	                                 DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8X8_UNORM,
	                                 DXGI_FORMAT_B8G8R8X8_UNORM_SRGB, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_D24_UNORM_S8_UINT,
	                                 DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D32_FLOAT_S8X24_UINT};
	if (f == 25)
		return DXGI_FORMAT_R11G11B10_FLOAT;
	if (f < 1 || f >= (int)(sizeof(is) / sizeof(*is)))
		return DXGI_FORMAT_UNKNOWN;
	if (typeless || f >= 11) // depth: always, so that it can be read as well
		switch (f) {
		case 4: case 5: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
		case 6: case 7: return DXGI_FORMAT_B8G8R8A8_TYPELESS;
		case 8: case 9: return DXGI_FORMAT_B8G8R8X8_TYPELESS;
		case 10: return DXGI_FORMAT_R16G16B16A16_TYPELESS;
		case 11: return DXGI_FORMAT_R16_TYPELESS;
		case 12: return DXGI_FORMAT_R24G8_TYPELESS;
		case 13: return DXGI_FORMAT_R32_TYPELESS;
		case 14: return DXGI_FORMAT_R32G8X24_TYPELESS;
		}
	return is[f];
}

static BOOL is_chain(const void *p)
{
	EnterCriticalSection(&lock);
	const struct chain *c = chains;
	while (c && c != p)
		c = c->next;
	LeaveCriticalSection(&lock);
	return c != NULL;
}

OVR ovrResult ovr_CreateTextureSwapChainDX(void *s, IUnknown *device, const ovrTextureSwapChainDesc *d, struct chain **out)
{
	if (s != &me || !device || !d || !out)
		return ovrError_InvalidParameter;
	*out = NULL;
	ID3D11Device *dev = NULL;
	if (FAILED(IUnknown_QueryInterface(device, &IID_ID3D11Device, (void **)&dev)))
		return fail(ovrError_Unsupported, "only Direct3D 11 so far");
	const DXGI_FORMAT f = format_of(d->format, d->misc & 1);
	if (!f || d->type != 0) {
		ID3D11Device_Release(dev);
		return fail(ovrError_Unsupported, "a kind of texture that is not known");
	}
	const BOOL depth = d->format >= 11 && d->format <= 14;
	D3D11_TEXTURE2D_DESC t = {.Width = d->width, .Height = d->height, .MipLevels = max(d->mips, 1), .ArraySize = max(d->array, 1), .Format = f,
	                          .SampleDesc = {max(d->samples, 1), 0}, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
	t.BindFlags |= (d->bind & 1 && !depth ? D3D11_BIND_RENDER_TARGET : 0) | (d->bind & 2 ? D3D11_BIND_UNORDERED_ACCESS : 0) | (depth ? D3D11_BIND_DEPTH_STENCIL : 0);
	if (d->misc & 2)
		t.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS, t.BindFlags |= D3D11_BIND_RENDER_TARGET;
	struct chain *c = calloc(1, sizeof(*c));
	c->desc = *d, c->length = d->still ? 1 : 3;
	HRESULT e = S_OK;
	for (int i = 0; i < c->length && SUCCEEDED(e); i++)
		e = ID3D11Device_CreateTexture2D(dev, &t, NULL, &c->texture[i]);
	ID3D11Device_Release(dev);
	note("textures %dx%d, format %d, %d of them, bind %x, misc %x: %lx", d->width, d->height, d->format, c->length, d->bind, d->misc, (unsigned long)e);
	if (FAILED(e)) {
		for (int i = 0; i < c->length; i++)
			if (c->texture[i])
				ID3D11Texture2D_Release(c->texture[i]);
		free(c);
		return fail(ovrError_RuntimeException, "a texture could not be made");
	}
	EnterCriticalSection(&lock);
	c->next = chains, chains = c;
	LeaveCriticalSection(&lock);
	*out = c;
	return ovrSuccess;
}
OVR ovrResult ovr_GetTextureSwapChainBufferDX(void *s, struct chain *c, int i, IID iid, void **out)
{
	(void)s;
	if (!is_chain(c))
		return ovrError_TextureSwapChainInvalid;
	if (i == -1)
		i = c->index;
	return i >= 0 && i < c->length && SUCCEEDED(ID3D11Texture2D_QueryInterface(c->texture[i], &iid, out)) ? ovrSuccess : ovrError_InvalidParameter;
}
OVR ovrResult ovr_GetTextureSwapChainLength(void *s, struct chain *c, int *n) { (void)s; if (!is_chain(c) || !n) return ovrError_TextureSwapChainInvalid; *n = c->length; return ovrSuccess; }
OVR ovrResult ovr_GetTextureSwapChainCurrentIndex(void *s, struct chain *c, int *i) { (void)s; if (!is_chain(c) || !i) return ovrError_TextureSwapChainInvalid; *i = c->index; return ovrSuccess; }
OVR ovrResult ovr_GetTextureSwapChainDesc(void *s, struct chain *c, ovrTextureSwapChainDesc *d) { (void)s; if (!is_chain(c) || !d) return ovrError_TextureSwapChainInvalid; *d = c->desc; return ovrSuccess; }
OVR ovrResult ovr_CommitTextureSwapChain(void *s, struct chain *c)
{
	(void)s;
	if (!is_chain(c))
		return ovrError_TextureSwapChainInvalid;
	c->done = c->index, c->fresh = 1;
	c->index = (c->index + 1) % c->length;
	return ovrSuccess;
}
OVR void ovr_DestroyTextureSwapChain(void *s, struct chain *c)
{
	(void)s;
	if (!c || !is_chain(c))
		return;
	EnterCriticalSection(&lock);
	struct chain **at = &chains;
	while (*at != c)
		at = &(*at)->next;
	*at = c->next;
	LeaveCriticalSection(&lock);
	for (int i = 0; i < MENUS; i++)
		if (menus[i].texture == c)
			menus[i].texture = NULL;
	for (int i = 0; i < c->length; i++)
		ID3D11Texture2D_Release(c->texture[i]);
	free(c);
}

// The picture for a monitor: a texture that stays black. Nobody sees it here
OVR ovrResult ovr_CreateMirrorTextureDX(void *s, IUnknown *device, const ovrMirrorTextureDesc *m, struct chain **out)
{
	if (!m)
		return ovrError_InvalidParameter;
	const ovrTextureSwapChainDesc d = {.format = m->format, .array = 1, .width = m->width, .height = m->height, .mips = 1, .samples = 1, .still = 1, .misc = m->misc & 1, .bind = 1};
	return ovr_CreateTextureSwapChainDX(s, device, &d, out);
}
OVR ovrResult ovr_CreateMirrorTextureWithOptionsDX(void *s, IUnknown *device, const ovrMirrorTextureDesc *m, struct chain **out) { return ovr_CreateMirrorTextureDX(s, device, m, out); }
OVR ovrResult ovr_GetMirrorTextureBufferDX(void *s, struct chain *c, IID iid, void **out) { return ovr_GetTextureSwapChainBufferDX(s, c, 0, iid, out); }
OVR void ovr_DestroyMirrorTexture(void *s, struct chain *c) { ovr_DestroyTextureSwapChain(s, c); }

OVR ovrSizei ovr_GetFovTextureSize(void *s, int eye, ovrFovPort f, float scale)
{
	(void)s;
	const ovrFovPort whole = eye_fov(eye);
	uint32_t w = 1440, h = 1600;
	if (sys)
		CALL(sys, S_SIZE, void (VRT *)(uint32_t *, uint32_t *))(&w, &h);
	ONCE("SteamVR's size for an eye: %ux%u, the game multiplies it by %.2f", w, h, scale);
	return (ovrSizei){(int)((float)w * scale * (f.left + f.right) / (whole.left + whole.right)), (int)((float)h * scale * (f.up + f.down) / (whole.up + whole.down))};
}

static ovrPosef eye_from_head(int eye)
{
	vrMatrix m = {{{1, 0, 0, eye ? .032f : -.032f}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
	if (sys)
		m = CALL(sys, S_EYE, vrMatrix (VRT *)(int))(eye);
	return pose_of(&m);
}
OVR ovrEyeRenderDesc2 ovr_GetRenderDesc2(void *s, int eye, ovrFovPort f)
{
	const ovrSizei z = ovr_GetFovTextureSize(s, eye, f, 1);
	return (ovrEyeRenderDesc2){eye, f, {eye ? z.w : 0, 0, z.w, z.h}, {(float)z.w / (f.left + f.right), (float)z.h / (f.up + f.down)}, eye_from_head(eye)};
}
OVR ovrEyeRenderDesc ovr_GetRenderDesc(void *s, int eye, ovrFovPort f)
{
	const ovrEyeRenderDesc2 d = ovr_GetRenderDesc2(s, eye, f);
	return (ovrEyeRenderDesc){d.eye, d.fov, d.view, d.pixels, d.from_head.p};
}

// A flat picture in the room is an overlay of SteamVR's. It is shown above the game's picture, whatever stands in front of it: as Meta's runtime does
static void menu(int k, const ovrLayerHeader *h, const ovrQuadBody *q)
{
	struct menu *m = &menus[k];
	if (!flat)
		return;
	if (!m->handle) {
		char key[64];
		snprintf(key, sizeof(key), "quest1.ovr.%lu.%d", GetCurrentProcessId(), k);
		const int e = CALL(flat, O_MAKE, int (VRT *)(const char *, const char *, uint64_t *))(key, "Menu", &m->handle);
		if (e || !m->handle) {
			ONCE("SteamVR makes no overlay: %d", e);
			m->handle = 0;
			return;
		}
		CALL(flat, O_ORDER, int (VRT *)(uint64_t, uint32_t))(m->handle, (uint32_t)k);
		CALL(flat, O_FLAG, int (VRT *)(uint64_t, int, BOOLEAN))(m->handle, 1 << 21, 1); // colours are multiplied with their alpha already
	}
	const struct chain *c = q->texture;
	const float w = (float)c->desc.width, h_ = (float)c->desc.height;
	float part[4] = {(float)q->view.x / w, (float)q->view.y / h_, (float)(q->view.x + q->view.w) / w, (float)(q->view.y + q->view.h) / h_};
	if (h->flags & ovrLayerFlag_BottomLeft) {
		const float t = part[1];
		part[1] = part[3], part[3] = t;
	}
	const vrMatrix at = matrix_of(q->centre);
	CALL(flat, O_PART, int (VRT *)(uint64_t, const float *))(m->handle, part);
	CALL(flat, O_WIDTH, int (VRT *)(uint64_t, float))(m->handle, q->size.x);
	if (h->flags & ovrLayerFlag_OnHead)
		CALL(flat, O_ON_DEVICE, int (VRT *)(uint64_t, uint32_t, const vrMatrix *))(m->handle, 0, &at);
	else
		CALL(flat, O_PLACE, int (VRT *)(uint64_t, int, const vrMatrix *))(m->handle, me.floor, &at);
	if (m->texture != c || m->index != c->done || c->fresh) { // a still menu is not copied again for every frame
		const vrTexture t = {c->texture[c->done], 0, 0};
		const int e = CALL(flat, O_TEXTURE, int (VRT *)(uint64_t, const vrTexture *))(m->handle, &t);
		if (e)
			ONCE("SteamVR refuses a menu's picture: %d", e);
		m->texture = q->texture, m->index = c->done;
		q->texture->fresh = 0;
	}
	if (!m->shown)
		CALL(flat, O_SHOW, int (VRT *)(uint64_t))(m->handle), m->shown = 1;
	ONCE("menu: %dx%d, %.2f x %.2f m, flags %x", q->view.w, q->view.h, (double)q->size.x, (double)q->size.y, h->flags);
}

//! Steam's menu, from which the game was started, stays open over a game that SteamVR did not start, and has the controllers as long: metapc-run closes it
static DWORD WINAPI first_picture(void *none)
{
	char port[16];
	WSADATA w;
	(void)none;
	if (!GetEnvironmentVariableA("QUEST1_METAPC_ASK", port, sizeof(port)) || WSAStartup(MAKEWORD(2, 2), &w))
		return 0;
	const SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
	const struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((u_short)atoi(port)), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	if (s != INVALID_SOCKET && !connect(s, (const struct sockaddr *)&a, sizeof(a)))
		send(s, "shown\n", 6, 0);
	if (s != INVALID_SOCKET)
		closesocket(s);
	WSACleanup();
	return 0;
}

static ovrResult show(const ovrLayerHeader *const *layers, unsigned n)
{
	int shown = 0, k = 0;
	for (unsigned i = 0; layers && i < n; i++) {
		const ovrLayerHeader *h = layers[i];
		if (!h || !h->type)
			continue;
		if (h->type == ovrLayer_Quad) {
			const char *b = (const char *)(h + 1);
			if (!is_chain(*(void *const *)(const void *)b))
				b += 128;
			const ovrQuadBody *q = (const ovrQuadBody *)(const void *)b;
			if (is_chain(q->texture) && k < MENUS)
				menu(k++, h, q);
			continue;
		}
		if (h->type != ovrLayer_EyeFov && h->type != ovrLayer_EyeFovDepth && h->type != ovrLayer_EyeMatrix) {
			ONCE("a layer of kind %d is not shown", h->type);
			continue;
		}
		if (shown) {
			ONCE("a second picture for the eyes is not shown");
			continue;
		}
		// the body begins right behind the header, or 128 bytes later in games of later versions: where one of our own textures is
		const char *b = (const char *)(h + 1);
		if (!is_chain(*(void *const *)(const void *)b))
			b += 128;
		const ovrEyeFovBody *l = (const ovrEyeFovBody *)(const void *)b;
		const ovrEyeMatrixBody *x = (const ovrEyeMatrixBody *)(const void *)b;
		if (!is_chain(l->texture[0])) {
			ONCE("a layer without a texture of ours");
			return ovrError_InvalidParameter;
		}
		ONCE("layer: kind %d, flags %x, body at %d, eye %dx%d", h->type, h->flags, (int)(b - (const char *)h), l->view[0].w, l->view[0].h);
		for (int eye = 0; eye < 2; eye++) {
			struct chain *c = l->texture[eye] && is_chain(l->texture[eye]) ? l->texture[eye] : l->texture[0]; // both in one
			const ovrFovPort sees = eye_fov(eye), drawn = h->type == ovrLayer_EyeMatrix ? sees : l->fov[eye];
			float part[4];
			part_of(l->view[eye], c->desc.width, c->desc.height, drawn, sees, h->flags & ovrLayerFlag_BottomLeft, part);
			const ovrPosef eye_at = h->type == ovrLayer_EyeMatrix ? x->pose[eye] : l->pose[eye];
			if (!eye)
				learn_age(joined(eye_at, undone(eye_from_head(eye))));
			// where the head was when the game drew this: SteamVR turns the picture by what has changed since
			vrTexturePose t = {{c->texture[c->done], 0, 0}, matrix_of(joined(eye_at, undone(eye_from_head(eye))))};
			const int e = CALL(comp, C_SUBMIT, int (VRT *)(int, const void *, const float *, int))(eye, &t, part, 8);
			if (e) {
				ONCE("SteamVR refuses a picture: %d", e);
				me.visible = 0;
			}
		}
		shown = 1;
		static int told;
		if (!told) {
			told = 1;
			const HANDLE t = CreateThread(NULL, 0, first_picture, NULL, 0, NULL);
			if (t)
				CloseHandle(t);
		}
	}
	for (; flat && k < MENUS; k++) // those that the game shows no more
		if (menus[k].shown)
			CALL(flat, O_HIDE, int (VRT *)(uint64_t))(menus[k].handle), menus[k].shown = 0;
	return me.visible ? ovrSuccess : ovrSuccess_NotVisible;
}

OVR ovrResult ovr_SubmitFrame2(void *s, long long frame, const void *scale, const ovrLayerHeader *const *layers, unsigned n)
{
	(void)frame, (void)scale;
	if (s != &me || !sys)
		return ovrError_InvalidSession;
	if (!me.waited)
		wait_frame();
	const ovrResult r = show(layers, n);
	wait_frame();
	return r;
}
OVR ovrResult ovr_SubmitFrame(void *s, long long frame, const void *scale, const ovrLayerHeader *const *layers, unsigned n) { return ovr_SubmitFrame2(s, frame, scale, layers, n); }
OVR ovrResult ovr_WaitToBeginFrame(void *s, long long frame) { (void)frame; if (s != &me || !sys) return ovrError_InvalidSession; wait_frame(); return ovrSuccess; }
OVR ovrResult ovr_BeginFrame(void *s, long long frame) { (void)frame; return s == &me ? ovrSuccess : ovrError_InvalidSession; }
OVR ovrResult ovr_EndFrame(void *s, long long frame, const void *scale, const ovrLayerHeader *const *layers, unsigned n)
{
	(void)frame, (void)scale;
	return s == &me && sys ? show(layers, n) : ovrError_InvalidSession;
}

// ---- the rest

OVR ovrResult ovr_GetPerfStats(void *s, char *o) { (void)s; if (o) { memset(o, 0, 292); *(float *)(void *)(o + 288) = 1; } return ovrSuccess; }
OVR ovrResult ovr_ResetPerfStats(void *s) { (void)s; return ovrSuccess; }
OVR ovrBool ovr_GetBool(void *s, const char *n, ovrBool v) { (void)s, (void)n; return v; }
OVR ovrBool ovr_SetBool(void *s, const char *n, ovrBool v) { (void)s, (void)n, (void)v; return 1; }
OVR int ovr_GetInt(void *s, const char *n, int v) { (void)s, (void)n; return v; }
OVR ovrBool ovr_SetInt(void *s, const char *n, int v) { (void)s, (void)n, (void)v; return 1; }
OVR float ovr_GetFloat(void *s, const char *n, float v) { (void)s; return n && !strcmp(n, "IPD") ? 2 * fabsf(eye_from_head(1).p.x) : v; }
OVR ovrBool ovr_SetFloat(void *s, const char *n, float v) { (void)s, (void)n, (void)v; return 1; }
OVR unsigned ovr_GetFloatArray(void *s, const char *n, float *v, unsigned most) { (void)s, (void)n, (void)v, (void)most; return 0; }
OVR ovrBool ovr_SetFloatArray(void *s, const char *n, const float *v, unsigned k) { (void)s, (void)n, (void)v, (void)k; return 1; }
OVR const char *ovr_GetString(void *s, const char *n, const char *v) { (void)s, (void)n; return v; }
OVR ovrBool ovr_SetString(void *s, const char *n, const char *v) { (void)s, (void)n, (void)v; return 1; }
OVR ovrResult ovr_CreateTextureSwapChainGL(void *s, const void *d, void **o) { (void)s, (void)d; if (o) *o = NULL; return fail(ovrError_Unsupported, "a game with OpenGL"); }
OVR ovrResult ovr_CreateTextureSwapChainVk(void *s, void *dev, const void *d, void **o) { (void)s, (void)dev, (void)d; if (o) *o = NULL; return fail(ovrError_Unsupported, "a game with Vulkan"); }

// ---- asked for by later versions of the game side: what there is none of here is said to be missing, and the game takes its usual way
#define NONE(name, args) OVR ovrResult name args { ONCE("call: " #name ": there is none"); return ovrError_Unsupported; }
NONE(ovr_GetAudioDeviceOutWaveId, (UINT *id))
NONE(ovr_GetAudioDeviceInWaveId, (UINT *id))
NONE(ovr_GetAudioDeviceOutGuidStr, (WCHAR *name))
NONE(ovr_GetAudioDeviceInGuidStr, (WCHAR *name))
NONE(ovr_GetAudioDeviceOutGuid, (GUID *id))
NONE(ovr_GetAudioDeviceInGuid, (GUID *id))
NONE(ovr_GetFovStencil, (void *s, const void *what, void *mesh))
NONE(ovr_EnableExtension, (void *s, int extension))
NONE(ovr_Lookup, (const char *name, void **data))
NONE(ovr_SetExternalCameraProperties, (void *s, const char *name, const void *in, const void *ex))
NONE(ovr_BodyConfigBodyTracking, (void))
NONE(ovr_BodyGetPose, (void))
NONE(ovr_BodyGetSkeleton, (void))
NONE(ovr_BodyGetState, (void))
NONE(ovr_CreateMirrorTextureGL, (void))
NONE(ovr_CreateMirrorTextureWithOptionsGL, (void))
NONE(ovr_CreateMirrorTextureWithOptionsVk, (void))
NONE(ovr_EnableHybridRaycast, (void))
NONE(ovr_EnumerateInstanceExtensionProperties, (void))
NONE(ovr_GetControllerPositionUncertainty, (void))
NONE(ovr_GetCurrentHandInputState, (void))
NONE(ovr_GetHandMesh, (void))
NONE(ovr_GetHandPose, (void))
NONE(ovr_GetHandSkeleton, (void))
NONE(ovr_GetHybridInputFocus, (void))
NONE(ovr_GetInstanceProcAddr, (void))
NONE(ovr_GetMirrorTextureBufferGL, (void))
NONE(ovr_GetMirrorTextureBufferVk, (void))
NONE(ovr_GetSessionPhysicalDeviceVk, (void))
NONE(ovr_GetTextureSwapChainBufferGL, (void))
NONE(ovr_GetTextureSwapChainBufferVk, (void))
NONE(ovr_HideDesktopWindow, (void))
NONE(ovr_InitDesktopWindow, (void))
NONE(ovr_InitializeInternalInterface, (void))
NONE(ovr_QueryDistortion, (void))
OVR ovrResult ovr_ReportClientInfo(void) { return ovrSuccess; }
NONE(ovr_SetSynchronizationQueueVk, (void))
NONE(ovr_ShowAvatarHands, (void))
NONE(ovr_ShowDesktopWindow, (void))
NONE(ovr_ShowKeyboard, (void))
NONE(ovr_WaitFrame, (void))
// Asked for at the start of every game with Meta's plugin for Unity, whatever it draws with; an error here ended its VR. None is needed: an empty list
typedef struct { char id[8]; } ovrGraphicsLuid;
static ovrResult no_names(char *names, uint32_t *size)
{
	if (!size)
		return ovrError_InvalidParameter;
	const uint32_t room = *size;
	*size = 1;
	if (names && room)
		names[0] = 0;
	return ovrSuccess;
}
OVR ovrResult ovr_GetInstanceExtensionsVk(ovrGraphicsLuid gpu, char *names, uint32_t *size) { (void)gpu; return no_names(names, size); }
OVR ovrResult ovr_GetDeviceExtensionsVk(ovrGraphicsLuid gpu, char *names, uint32_t *size) { (void)gpu; return no_names(names, size); }
OVR ovrResult ovr_IsExtensionSupported(void *s, int extension, ovrBool *yes)
{
	(void)s, (void)extension;
	if (!yes)
		return ovrError_InvalidParameter;
	*yes = 0;
	return ovrSuccess;
}
OVR ovrResult ovr_GetExternalCameras(void *s, void *cameras, unsigned *n)
{
	(void)s, (void)cameras;
	if (!n)
		return ovrError_InvalidParameter;
	*n = 0;
	return ovrSuccess;
}
typedef struct { int32_t space; } ovrHmdColorDesc; // 0: not known
OVR ovrHmdColorDesc ovr_GetHmdColorDesc(void *s) { (void)s; return (ovrHmdColorDesc){0}; }
OVR ovrResult ovr_SetClientColorDesc(void *s, const ovrHmdColorDesc *d) { (void)s, (void)d; return ovrSuccess; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, void *x)
{
	(void)x;
	if (why == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(h), InitializeCriticalSection(&lock);
	return TRUE;
}
