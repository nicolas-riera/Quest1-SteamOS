// quest1_overlayview: the Steam client's VR stream (Remote Play spectator) fed with the headset's VR view.
//
// A Remote Play session that asks for the spectator view (k_EStreamControlSetSpectatorMode) makes the Steam client
// stream the VR view itself (CVRStreamThread): every frame it calls IVROverlayView::AcquireOverlayView on
// SteamVR's spectator overlay with no native device, i.e. for an OpenGL texture in its current context, and encodes
// that. vrclient serves such a view by importing the overlay's Vulkan image into OpenGL with GL_EXT_memory_object_fd
// (CSharedImageLinux), and calls glCreateMemoryObjectsEXT without checking the extension exists. steam.service
// hides GL_EXT_memory_object* and GL_EXT_semaphore* (Steam's GL is llvmpipe, which cannot import the Adreno's
// memory; for its own overlays vrclient then copies through the CPU), so the pointer was null and Steam died with
// SIGSEGV at address 0, taking vrcompositor with it (SteamVR 2.17 and 2.19 alike). The other ways to that overlay
// fail here too: a Vulkan view crashes the same way (vrclient never loaded its Vulkan entry points in this process:
// null vkGetDeviceProcAddr), and IVROverlay::GetOverlayImageData only reads raw or file overlays
// (VROverlayError_InvalidTexture).
//
// Steam reaches vrclient through its own libopenvr_api.so (dlsym "VR_GetGenericInterface"). dlsym is wrapped here,
// and the IVROverlayView_003 it hands out is a proxy. An OpenGL view is a constant 1280x720 texture of the caller's
// context, uploaded once: the picture itself goes into the encoder's input without Steam's OpenGL, by
// libquest1_v4l2.so (quest1_v4l2.c "Steam's VR stream"), which this proxy tells that the spectator is on (each
// view) and which then copies Monado's NV12 spectator frames (/dev/shm/quest1-spectator, made while
// /tmp/quest1-spectator exists) into each raw frame, or dark blue after 0.5 s without one, as q1screencast did. The
// trigger is made on the first request and removed 3 s after the last one, if made here. A first version converted
// every frame to RGBA and uploaded it into llvmpipe, where Steam converted it back to NV12: ~5 frames a second.
// Vulkan and D3D11 requests go through untouched.
#define _GNU_SOURCE
#include <GL/gl.h>
#include <GL/glext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wrap_list.h"

#define EXPORT __attribute__((visibility("default")))
#define LOG(...) fprintf(stderr, "quest1_overlayview: " __VA_ARGS__)

// openvr.h
enum { DeviceType_DirectX11 = 0, DeviceType_Vulkan = 1 };
enum { TextureType_OpenGL = 1 };
enum { VROverlayError_None = 0, VROverlayError_RequestFailed = 23 };
typedef struct {
	void *handle;
	int32_t eType;
} VRNativeDevice_t;
typedef struct {
	void *handle;
	int32_t eType, eColorSpace;
} Texture_t;
typedef struct {
	uint64_t overlayHandle;
	Texture_t texture;
	float bounds[4];
} VROverlayView_t;

typedef int acquire_fn(void *self, uint64_t overlay, VRNativeDevice_t *dev, void *view, uint32_t size);
typedef int release_fn(void *self, void *view);
typedef void post_fn(void *self, uint64_t overlay, const void *event);
typedef bool permitted_fn(void *self, uint64_t overlay);
// the C table ("FnTable:IVROverlayView_003") has the same functions without the object
typedef int fnt_acquire_fn(uint64_t overlay, VRNativeDevice_t *dev, void *view, uint32_t size);
typedef int fnt_release_fn(void *view);

static void *(*real_dlsym)(void *, const char *);

static void *real_dlsym_get(void)
{
	if (!real_dlsym) {
		real_dlsym = (void *(*)(void *, const char *))dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.34");
		if (!real_dlsym)
			real_dlsym = (void *(*)(void *, const char *))dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.17");
	}
	return (void *)real_dlsym;
}

static void *lib_sym(const char *lib, const char *name)
{
	void *h = dlopen(lib, RTLD_NOW | RTLD_NOLOAD);
	if (!h)
		h = dlopen(lib, RTLD_NOW);
	return h && real_dlsym_get() ? real_dlsym(h, name) : NULL;
}

// --- OpenGL: one texture per overlay in the caller's context ---
static struct {
	bool ok;
#define GLF(n, r, a) r(*n) a;
	GLF(GenTextures, void, (GLsizei, GLuint *))
	GLF(BindTexture, void, (GLenum, GLuint))
	GLF(TexImage2D, void, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *))
	GLF(TexSubImage2D, void, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *))
	GLF(TexParameteri, void, (GLenum, GLenum, GLint))
	GLF(PixelStorei, void, (GLenum, GLint))
	GLF(GetIntegerv, void, (GLenum, GLint *))
	GLF(BindBuffer, void, (GLenum, GLuint))
#undef GLF
} gl;

static bool gl_init(void)
{
	if (gl.ok)
		return true;
#define G(n) gl.n = lib_sym("libGL.so.1", "gl" #n)
	G(GenTextures);
	G(BindTexture);
	G(TexImage2D);
	G(TexSubImage2D);
	G(TexParameteri);
	G(PixelStorei);
	G(GetIntegerv);
	G(BindBuffer);
#undef G
	gl.ok = gl.GenTextures && gl.BindTexture && gl.TexImage2D && gl.TexSubImage2D && gl.TexParameteri &&
	        gl.PixelStorei && gl.GetIntegerv && gl.BindBuffer;
	if (!gl.ok)
		LOG("no OpenGL entry points\n");
	return gl.ok;
}

struct gltex {
	uint64_t overlay;
	GLuint tex;
	uint32_t w, h;
};

static void gl_upload(struct gltex *g, const void *rgba, uint32_t w, uint32_t h)
{
	GLint prev_tex = 0, prev_align = 4, prev_row = 0, prev_pbo = 0;
	gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
	gl.GetIntegerv(GL_UNPACK_ALIGNMENT, &prev_align);
	gl.GetIntegerv(GL_UNPACK_ROW_LENGTH, &prev_row);
	gl.GetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &prev_pbo);
	if (prev_pbo)
		gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
	gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	if (!g->tex)
		gl.GenTextures(1, &g->tex);
	gl.BindTexture(GL_TEXTURE_2D, g->tex);
	if (g->w != w || g->h != h) {
		gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		// overlay pixels are sRGB-encoded, as the texture vrclient would import (R8G8B8A8_SRGB)
		gl.TexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
		g->w = w;
		g->h = h;
	} else {
		gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	}
	gl.BindTexture(GL_TEXTURE_2D, prev_tex);
	gl.PixelStorei(GL_UNPACK_ALIGNMENT, prev_align);
	gl.PixelStorei(GL_UNPACK_ROW_LENGTH, prev_row);
	if (prev_pbo)
		gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, prev_pbo);
}

static int refuse(uint64_t overlay, void *view, uint32_t size, const char *why)
{
	static int logged;
	if (logged++ < 4)
		LOG("OpenGL view of overlay %#llx refused: %s\n", (unsigned long long)overlay, why);
	if (view && size)
		memset(view, 0, size);
	return VROverlayError_RequestFailed;
}

static pthread_mutex_t view_lock = PTHREAD_MUTEX_INITIALIZER;

typedef void *get_generic_fn(const char *version, int *error);

#define SPECT_TRIGGER "/tmp/quest1-spectator"
#define VIEW_W 1280
#define VIEW_H 720

static struct {
	bool made_trigger;
	struct timespec last; // the last request
	bool reaper;
	void (*shim_spectator)(void);
	bool shim_looked;
} sp;
static _Atomic uint64_t served_ns; // the last view served (CLOCK_MONOTONIC ns), read by skip_gl

static double since(const struct timespec *t)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - t->tv_sec) + (now.tv_nsec - t->tv_nsec) / 1e9;
}

// removes the trigger made here 3 s after the last request (Monado frees its side 5 s later)
static void *reaper(void *arg)
{
	(void)arg;
	for (;;) {
		sleep(1);
		pthread_mutex_lock(&view_lock);
		if (sp.made_trigger && since(&sp.last) > 3) {
			unlink(SPECT_TRIGGER);
			sp.made_trigger = false;
			LOG("spectator view no longer asked for: %s removed\n", SPECT_TRIGGER);
		}
		pthread_mutex_unlock(&view_lock);
	}
	return NULL;
}

//! An OpenGL view (no native device) of the spectator overlay: see the top of the file
static int gl_view(uint64_t overlay, void *view, uint32_t size)
{
	static struct gltex tex;
	static unsigned long served;
	if (!view || size < sizeof(VROverlayView_t))
		return refuse(overlay, view, size, "view too small");
	pthread_mutex_lock(&view_lock);
	const char *why = NULL;
	if (!gl_init()) {
		why = "no OpenGL";
		goto out;
	}
	if (!sp.shim_looked) {
		sp.shim_looked = true;
		*(void **)&sp.shim_spectator = real_dlsym_get() ? real_dlsym(RTLD_DEFAULT, "quest1_v4l2_spectator") : NULL;
		if (!sp.shim_spectator)
			LOG("libquest1_v4l2.so has no quest1_v4l2_spectator: the stream shows the constant texture\n");
	}
	if (sp.shim_spectator)
		sp.shim_spectator();
	clock_gettime(CLOCK_MONOTONIC, &sp.last);
	atomic_store(&served_ns, (uint64_t)sp.last.tv_sec * 1000000000ull + sp.last.tv_nsec);
	if (!sp.reaper) {
		pthread_t t;
		sp.reaper = pthread_create(&t, NULL, reaper, NULL) == 0;
		if (sp.reaper)
			pthread_detach(t);
	}
	if (access(SPECT_TRIGGER, F_OK) != 0) {
		int fd = open(SPECT_TRIGGER, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (fd >= 0) {
			close(fd);
			sp.made_trigger = true;
			LOG("spectator view asked for: %s made\n", SPECT_TRIGGER);
		}
	}
	if (!tex.tex) {
		// dark blue (#1b2838): what the encoder input would show if the shim ever left it alone
		uint8_t *px = malloc((size_t)VIEW_W * VIEW_H * 4);
		if (!px) {
			why = "out of memory";
			goto out;
		}
		for (size_t i = 0; i < (size_t)VIEW_W * VIEW_H; i++)
			memcpy(px + i * 4, "\x1b\x28\x38\xff", 4);
		tex.overlay = overlay;
		gl_upload(&tex, px, VIEW_W, VIEW_H);
		free(px);
		if (!tex.tex) {
			// no current context or no working GL: refused, not refilled at every call (2026-12-04: a broken GL
			// loader made this loop take half a core for the whole session)
			tex.w = tex.h = 0;
			why = "glGenTextures gave no texture (no OpenGL context?)";
			goto out;
		}
	}
	VROverlayView_t o = {overlay, {(void *)(uintptr_t)tex.tex, TextureType_OpenGL, 0}, {0, 0, 1, 1}};
	if (served++ % 1800 == 0)
		LOG("spectator view served to Steam's VR stream (%lu views)\n", served);
	memset(view, 0, size);
	memcpy(view, &o, sizeof(o));
out:
	pthread_mutex_unlock(&view_lock);
	return why ? refuse(overlay, view, size, why) : VROverlayError_None;
}

// Steam's own OpenGL work on the view, skipped. Each frame its VR stream thread still drew the constant texture into
// its capture target and converted that to NV12 with shaders on llvmpipe: 2.4 cores of the headset's CPU during a
// spectator session (perf, 2026-12-04: 85 % of Steam's samples in llvmpipe's JIT code, four threads), all for a
// picture libquest1_v4l2.so then replaces with Monado's in the encoder's input. While this proxy served a view in the
// last second, draws and blits made from that thread do nothing. Steam takes its GL functions from
// SDL_GL_GetProcAddress, which libquest1_memtrim.so wraps (preloaded first) and hands each one to
// quest1_rpspectator_gl_proc below.
static __thread int8_t stream_thread; // 0: not known yet, 1: Steam's VR stream thread, -1: another thread

static bool skip_gl(void)
{
	if (!stream_thread) {
		char name[16] = {0};
		pthread_getname_np(pthread_self(), name, sizeof(name));
		stream_thread = strncmp(name, "CVRStreamThread", 15) == 0 ? 1 : -1;
	}
	if (stream_thread < 0)
		return false;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	uint64_t t = (uint64_t)now.tv_sec * 1000000000ull + now.tv_nsec, s = atomic_load(&served_ns);
	return s && t - s < 1000000000ull;
}

static void (*r_DrawArrays)(GLenum, GLint, GLsizei);
static void (*r_DrawElements)(GLenum, GLsizei, GLenum, const void *);
static void (*r_DrawArraysInstanced)(GLenum, GLint, GLsizei, GLsizei);
static void (*r_DrawElementsInstanced)(GLenum, GLsizei, GLenum, const void *, GLsizei);
static void (*r_DrawRangeElements)(GLenum, GLuint, GLuint, GLsizei, GLenum, const void *);
static void (*r_BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
static void (*r_DispatchCompute)(GLuint, GLuint, GLuint);
static _Atomic unsigned long skipped;

static bool skip_logged(void)
{
	if (!skip_gl())
		return false;
	unsigned long n = atomic_fetch_add(&skipped, 1);
	if (n % 10000 == 0)
		LOG("Steam's own OpenGL work for the VR stream skipped (%lu calls; the encoder gets Monado's frames)\n", n + 1);
	return true;
}

static void w_DrawArrays(GLenum m, GLint f, GLsizei c)
{
	if (!skip_logged())
		r_DrawArrays(m, f, c);
}
static void w_DrawElements(GLenum m, GLsizei c, GLenum t, const void *i)
{
	if (!skip_logged())
		r_DrawElements(m, c, t, i);
}
static void w_DrawArraysInstanced(GLenum m, GLint f, GLsizei c, GLsizei n)
{
	if (!skip_logged())
		r_DrawArraysInstanced(m, f, c, n);
}
static void w_DrawElementsInstanced(GLenum m, GLsizei c, GLenum t, const void *i, GLsizei n)
{
	if (!skip_logged())
		r_DrawElementsInstanced(m, c, t, i, n);
}
static void w_DrawRangeElements(GLenum m, GLuint s, GLuint e, GLsizei c, GLenum t, const void *i)
{
	if (!skip_logged())
		r_DrawRangeElements(m, s, e, c, t, i);
}
static void w_BlitFramebuffer(GLint a, GLint b, GLint c, GLint d, GLint e, GLint f, GLint g, GLint h, GLbitfield m,
                              GLenum fl)
{
	if (!skip_logged())
		r_BlitFramebuffer(a, b, c, d, e, f, g, h, m, fl);
}
static void w_DispatchCompute(GLuint x, GLuint y, GLuint z)
{
	if (!skip_logged())
		r_DispatchCompute(x, y, z);
}

EXPORT void *quest1_rpspectator_gl_proc(const char *name, void *p)
{
	if (!name || !p)
		return p;
#define W(n)                                                                                                          \
	if (strcmp(name, "gl" #n) == 0) {                                                                              \
		*(void **)&r_##n = p;                                                                                  \
		return (void *)w_##n;                                                                                  \
	}
	W(DrawArrays)
	W(DrawElements)
	W(DrawArraysInstanced)
	W(DrawElementsInstanced)
	W(DrawRangeElements)
	W(BlitFramebuffer)
	W(DispatchCompute)
#undef W
	return p;
}

static bool is_gl(const VRNativeDevice_t *dev)
{
	return !dev || (dev->eType != DeviceType_Vulkan && dev->eType != DeviceType_DirectX11);
}

//! The release of a view gl_view made: nothing left to release in vrclient
static bool is_our_view(const void *view)
{
	const VROverlayView_t *v = view;
	return v && v->texture.eType == TextureType_OpenGL;
}

// --- the C++ interface: a proxy object whose first word is its own vtable ---
struct proxy {
	void **vtbl;
	void *real;
};

#define REAL_FN(p, i, type) ((type *)(*(void ***)(p)->real)[i])

static int p_acquire(struct proxy *p, uint64_t overlay, VRNativeDevice_t *dev, void *view, uint32_t size)
{
	if (is_gl(dev))
		return gl_view(overlay, view, size);
	return REAL_FN(p, 0, acquire_fn)(p->real, overlay, dev, view, size);
}

static int p_release(struct proxy *p, void *view)
{
	if (is_our_view(view))
		return VROverlayError_None;
	return REAL_FN(p, 1, release_fn)(p->real, view);
}

static void p_post(struct proxy *p, uint64_t overlay, const void *event)
{
	REAL_FN(p, 2, post_fn)(p->real, overlay, event);
}

static bool p_permitted(struct proxy *p, uint64_t overlay)
{
	return REAL_FN(p, 3, permitted_fn)(p->real, overlay);
}

static void *proxy_vtbl[] = {(void *)p_acquire, (void *)p_release, (void *)p_post, (void *)p_permitted};

// --- the C table ---
static fnt_acquire_fn *fnt_real_acquire;
static fnt_release_fn *fnt_real_release;

static int fnt_acquire(uint64_t overlay, VRNativeDevice_t *dev, void *view, uint32_t size)
{
	if (is_gl(dev))
		return gl_view(overlay, view, size);
	return fnt_real_acquire(overlay, dev, view, size);
}

static int fnt_release(void *view)
{
	if (is_our_view(view))
		return VROverlayError_None;
	return fnt_real_release(view);
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void *make_proxy(const void *real, void *arg)
{
	(void)arg;
	struct proxy *p = calloc(1, sizeof(*p));
	if (p) {
		p->vtbl = proxy_vtbl;
		p->real = (void *)real;
		LOG("IVROverlayView_003 wrapped (OpenGL views: the headset's VR view)\n");
	}
	return p;
}

static void *make_table(const void *real_table, void *arg)
{
	(void)arg;
	void *const *real = real_table;
	void **t = calloc(4, sizeof(void *));
	if (t) {
		memcpy(t, real, 4 * sizeof(void *));
		// the newest table's: the older ones belonged to a vrclient that SteamVR's restart has unloaded
		fnt_real_acquire = (fnt_acquire_fn *)real[0];
		fnt_real_release = (fnt_release_fn *)real[1];
		t[0] = (void *)fnt_acquire;
		t[1] = (void *)fnt_release;
		LOG("FnTable:IVROverlayView_003 wrapped (OpenGL views: the headset's VR view)\n");
	}
	return t;
}

// One wrapper per interface vrclient hands out (a new one after some SteamVR restarts), with no limit (wrap_list.h:
// with 8 at most, the 9th went out unwrapped and Steam crashed in its next spectator session). A wrapper asked through
// here again (Steam's stream client's libopenvr_api.so, src/v4l2shim/quest1_streamovr.c, sits between the caller and
// vrclient) is handed back as it is: wrapped twice, it would call itself.
static void *wrap(const char *version, void *iface)
{
	static struct wrap_entry *proxies, *tables;
	void *out = iface;
	if (!iface || !version)
		return iface;
	struct wrap_entry **list = !strcmp(version, "IVROverlayView_003")           ? &proxies
	                           : !strcmp(version, "FnTable:IVROverlayView_003") ? &tables
	                                                                            : NULL;
	if (!list)
		return iface;
	pthread_mutex_lock(&lock);
	out = wrap_list_get(list, iface, list == &proxies ? make_proxy : make_table, NULL, malloc);
	pthread_mutex_unlock(&lock);
	if (!out)
		// vrclient's own OpenGL view would crash Steam: no view at all is the safe answer
		LOG("%s not wrapped (out of memory): refused\n", version);
	return out;
}

// One wrapper per VR_GetGenericInterface found, each calling its own. 2026-12-12: with one pointer for all, a process
// that looks the function up in two libraries (Steam's stream client: SDL in our libopenvr_api.so, which looks it up in
// Valve's) had the first caller sent straight to the second library, past the first.
static get_generic_fn *real_get_generic[4];
#define GET_GENERIC(n) \
	static void *get_generic##n(const char *version, int *error) \
	{ \
		return wrap(version, real_get_generic[n](version, error)); \
	}
GET_GENERIC(0)
GET_GENERIC(1)
GET_GENERIC(2)
GET_GENERIC(3)
static get_generic_fn *const get_generic[4] = {get_generic0, get_generic1, get_generic2, get_generic3};

static void *get_generic_for(void *f)
{
	void *out = f; // more than 4 libraries: the 5th unwrapped (2026-12-16's dump: one used after many SteamVR restarts)
	pthread_mutex_lock(&lock);
	for (int i = 0; i < 4; i++)
		if (!real_get_generic[i] || real_get_generic[i] == (get_generic_fn *)f) {
			real_get_generic[i] = (get_generic_fn *)f;
			out = (void *)get_generic[i];
			break;
		}
	pthread_mutex_unlock(&lock);
	if (out == f)
		LOG("a 5th VR_GetGenericInterface: not wrapped, its OpenGL views would crash Steam\n");
	return out;
}

// Steam's dlsym. Anything but VR_GetGenericInterface goes straight on as a tail call, so that the real dlsym sees
// Steam's return address (RTLD_NEXT is resolved from the caller).
EXPORT void *dlsym(void *h, const char *name)
{
	if (!real_dlsym_get())
		return NULL;
	// Steam looks it up in libopenvr_api.so's handle. RTLD_NEXT/RTLD_DEFAULT lookups go on untouched: resolved from
	// here, RTLD_NEXT would find the caller itself (libquest1_v4l2.so's own VR_GetGenericInterface for vrlink looks
	// up the next one that way: endless recursion, vrlink crashed at start)
	if (h != RTLD_NEXT && h != RTLD_DEFAULT && !strcmp(name, "VR_GetGenericInterface")) {
		void *f = real_dlsym(h, name);
		return f ? get_generic_for(f) : NULL;
	}
#if defined(__has_attribute) && __has_attribute(musttail)
	__attribute__((musttail))
#endif
	return real_dlsym(h, name);
}
