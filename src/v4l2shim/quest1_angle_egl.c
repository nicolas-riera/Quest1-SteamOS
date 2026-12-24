// libquest1_angle_egl.so: libEGL.so.1 and libGL.so.1 for Steam's stream client and Steam's browser process (its VR
// overlay textures), and for them only: they are found under those names in /usr/local/lib/quest1-streamclient and
// /usr/local/lib/quest1-steambrowser, directories quest1_streamclient.c puts first in that process's library path.
// Everything goes to Steam's ANGLE (QUEST1_ANGLE_EGL, its libEGL.so: OpenGL ES on the Adreno's Vulkan).
//
// Who calls what in the client:
//  - SDL's OpenVR video driver calls EGL directly (libEGL.so.1 is linked into libSDL3) and asks for a desktop
//    OpenGL context: it gets an OpenGL ES 3.1 one, and eglGetProcAddress adds the desktop-only things the driver
//    uses (glCheckNamedFramebufferStatus, a depth renderbuffer of no stated size);
//  - vrclient (SteamVR's library, loaded so that it sees its own libGL.so.1 and libEGL.so.1 first) calls a few
//    OpenGL functions by name, looks for a GLX context then an EGL one, and shares the overlay's texture with
//    vrcompositor through GL_EXT_memory_object_fd, which ANGLE has on this Vulkan (GL_EXT_semaphore_fd is kept
//    from it: eglGetProcAddress, below);
//  - the client's video frames (decoded by venus into dma-bufs) are imported with EGL_EXT_image_dma_buf_import,
//    which this file adds (below: ANGLE has it only on a Vulkan with VK_EXT_image_drm_format_modifier).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "quest1_strips.h"

#define EXPORT __attribute__((visibility("default")))

static void *angle;
static int trace = -1; // QUEST1_ANGLE_EGL_TRACE: every call on stderr

static void *real(const char *name)
{
	if (!angle) {
		const char *p = getenv("QUEST1_ANGLE_EGL");
		angle = p ? dlopen(p, RTLD_NOW | RTLD_GLOBAL) : NULL;
		if (!angle) {
			fprintf(stderr, "quest1_angle_egl: %s: %s\n", p ? p : "QUEST1_ANGLE_EGL is not set", p ? dlerror() : "");
			abort();
		}
		trace = getenv("QUEST1_ANGLE_EGL_TRACE") != NULL;
	}
	return dlsym(angle, name);
}

static void *(*real_gpa)(const char *);

static void *gl(const char *name)
{
	if (!real_gpa && !(*(void **)&real_gpa = real("eglGetProcAddress")))
		return NULL;
	return real_gpa(name);
}

// the functions of EGL and OpenGL forwarded here take integers and pointers only and return one or nothing, so
// the arguments go on as they came (ten: glTexImage2D has nine)
typedef long (*fn10)(long, long, long, long, long, long, long, long, long, long);
#define FWD(name, lookup, target) \
	EXPORT long name(long a, long b, long c, long d, long e, long f, long g, long h, long i, long j) \
	{ \
		static fn10 p; \
		if (!p && !(p = (fn10)lookup(target))) { \
			fprintf(stderr, "quest1_angle_egl: ANGLE has no %s\n", target); \
			return 0; \
		} \
		long r = p(a, b, c, d, e, f, g, h, i, j); \
		if (trace > 0) \
			fprintf(stderr, "quest1_angle_egl: %s(%#lx, %#lx, %#lx, %#lx) = %#lx\n", #name, a, b, c, d, r); \
		return r; \
	}
static void *tex_image_lookup(const char *name);
#define EGL(name) FWD(name, real, #name)
#define GL(name) FWD(name, gl, #name)

EGL(eglGetDisplay) EGL(eglGetPlatformDisplay) EGL(eglGetPlatformDisplayEXT) EGL(eglInitialize) EGL(eglTerminate)
EGL(eglGetConfigs) EGL(eglGetConfigAttrib) EGL(eglDestroyContext) EGL(eglCreatePbufferSurface)
EGL(eglCreateWindowSurface) EGL(eglCreatePlatformWindowSurface) EGL(eglDestroySurface) EGL(eglMakeCurrent)
EGL(eglGetCurrentContext) EGL(eglGetCurrentDisplay) EGL(eglGetCurrentSurface) EGL(eglSwapBuffers)
EGL(eglSwapInterval) EGL(eglWaitNative) EGL(eglWaitGL) EGL(eglQueryAPI) EGL(eglQuerySurface)
EGL(eglQueryContext) EGL(eglGetError) EGL(eglReleaseThread) EGL(eglSurfaceAttrib) EGL(eglQueryDeviceStringEXT)
EGL(eglQueryDisplayAttribEXT) EGL(eglCreateImage) EGL(eglDestroyImage)
EGL(eglCreateSync) EGL(eglDestroySync) EGL(eglClientWaitSync) EGL(eglCreateSyncKHR)
EGL(eglDestroySyncKHR) EGL(eglClientWaitSyncKHR) EGL(eglWaitSyncKHR) EGL(eglDupNativeFenceFDANDROID)
EGL(eglBindTexImage) EGL(eglReleaseTexImage) EGL(eglCopyBuffers)

GL(glBindRenderbuffer) GL(glBindTexture) GL(glCheckFramebufferStatus) GL(glDeleteTextures) GL(glFinish) GL(glFlush)
GL(glGenTextures) GL(glGetError) GL(glGetIntegerv) GL(glGetRenderbufferParameteriv) GL(glGetStringi)
GL(glGetTexLevelParameteriv) GL(glPixelStorei) GL(glTexParameteri)
FWD(glTexImage2D, tex_image_lookup, "glTexImage2D") // linked or looked up: the same (Steam's browser, below)
FWD(glGetTexImage, gl, "glGetTexImageANGLE")

// no list of devices in this ANGLE; SDL then takes the default display
EXPORT unsigned int eglQueryDevicesEXT(int max, void **devices, int *num)
{
	(void)max;
	(void)devices;
	if (num)
		*num = 0;
	return 0;
}

// there is no GLX here: no context and no visual (the client's windowed mode is not this one). vrclient still asks
// GLX for the functions of the extensions, whatever the context is from: ANGLE's
#define NOGLX(name) \
	EXPORT long name(void) \
	{ \
		if (trace > 0) \
			fprintf(stderr, "quest1_angle_egl: %s: no GLX\n", #name); \
		return 0; \
	}
NOGLX(glXGetCurrentContext) NOGLX(glXGetCurrentDisplay) NOGLX(glXGetCurrentDrawable) NOGLX(glXMakeCurrent)
NOGLX(glXChooseFBConfig) NOGLX(glXGetVisualFromFBConfig)

// Steam's browser process, when SteamVR goes away, moves its pages to its desktop compositor ("GL Composer Thread",
// browsercomposer_gl.cpp), which loads GLX through a glad loader (glXGetProcAddress for every GLX 1.0-1.4 name) and
// calls glXQueryVersion and glXQueryExtensionsString without checking that they were found; the extensions string is
// loaded only for GLX 1.1 and up, and called whatever the version. Those were NULL here: the browser crashed at every
// SteamVR stop, then once more when Steam restarted it before SteamVR was back (2026-12-15: 2-3 crashes a restart,
// Steam's VR UI reloaded each time; none with llvmpipe, which has Mesa's GLX). So: GLX 1.4, no extensions, and every
// other GLX function a stub that fails (returns 0: False, None, NULL). The compositor then finds no visual and draws
// nothing, and the browser lives on until SteamVR is back (three SteamVR restarts, no crash).
EXPORT int glXQueryVersion(void *dpy, int *major, int *minor)
{
	if (major)
		*major = 1;
	if (minor)
		*minor = 4;
	return 1;
}
EXPORT const char *glXQueryExtensionsString(void *dpy, int screen)
{
	return "";
}
static long glx_fail(void)
{
	return 0;
}

EXPORT void *eglGetProcAddress(const char *name);
EXPORT void *glXGetProcAddress(const char *name)
{
	return eglGetProcAddress(name);
}
EXPORT void *glXGetProcAddressARB(const char *name)
{
	return eglGetProcAddress(name);
}

// --- a desktop OpenGL context asked for: an OpenGL ES 3.1 one
#define EGL_NONE 0x3038
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES3_BIT 0x40
#define EGL_OPENGL_BIT 0x8
#define EGL_OPENGL_ES_API 0x30A0
#define EGL_OPENGL_API 0x30A2
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30FD

EXPORT unsigned int eglBindAPI(unsigned int api)
{
	static unsigned int (*p)(unsigned int);
	if (!p && !(*(void **)&p = real("eglBindAPI")))
		return 0;
	unsigned int r = p(api == EGL_OPENGL_API ? EGL_OPENGL_ES_API : api);
	if (trace > 0)
		fprintf(stderr, "quest1_angle_egl: eglBindAPI(%#x) = %u\n", api, r);
	return r;
}

EXPORT unsigned int eglChooseConfig(void *dpy, const int *attr, void *configs, int size, int *num)
{
	static unsigned int (*p)(void *, const int *, void *, int, int *);
	if (!p && !(*(void **)&p = real("eglChooseConfig")))
		return 0;
	int a[64], n = 0;
	if (attr) {
		for (; n < 60 && attr[n] != EGL_NONE; n += 2) {
			a[n] = attr[n];
			a[n + 1] = attr[n] == EGL_RENDERABLE_TYPE && (attr[n + 1] & EGL_OPENGL_BIT) ? EGL_OPENGL_ES3_BIT : attr[n + 1];
		}
		a[n] = EGL_NONE;
		attr = a;
	}
	unsigned int r = p(dpy, attr, configs, size, num);
	if (trace > 0)
		fprintf(stderr, "quest1_angle_egl: eglChooseConfig = %u, %d configs\n", r, num ? *num : -1);
	return r;
}

EXPORT void *eglCreateContext(void *dpy, void *config, void *share, const int *attr)
{
	static void *(*p)(void *, void *, void *, const int *);
	if (!p && !(*(void **)&p = real("eglCreateContext")))
		return NULL;
	int a[64], n = 0;
	a[n++] = EGL_CONTEXT_MAJOR_VERSION;
	a[n++] = 3;
	a[n++] = EGL_CONTEXT_MINOR_VERSION;
	a[n++] = 1;
	for (int i = 0; attr && attr[i] != EGL_NONE && n < 60; i += 2) {
		if (attr[i] == EGL_CONTEXT_MAJOR_VERSION || attr[i] == EGL_CONTEXT_MINOR_VERSION ||
		    attr[i] == EGL_CONTEXT_OPENGL_PROFILE_MASK)
			continue;
		a[n++] = attr[i];
		a[n++] = attr[i + 1];
	}
	a[n] = EGL_NONE;
	void *r = p(dpy, config, share, a);
	if (trace > 0)
		fprintf(stderr, "quest1_angle_egl: eglCreateContext = %p\n", r);
	return r;
}

// --- the desktop-only things SDL's OpenVR driver uses
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_DEPTH_COMPONENT 0x1902
#define GL_DEPTH_COMPONENT24 0x81A6

// OpenGL 4.5's check of a framebuffer by name: bound for the check, the binding put back
static unsigned int q1_glCheckNamedFramebufferStatus(unsigned int fb, unsigned int target)
{
	static void (*get)(unsigned int, int *);
	static void (*bind)(unsigned int, unsigned int);
	static unsigned int (*check)(unsigned int);
	if (!check) {
		*(void **)&get = gl("glGetIntegerv");
		*(void **)&bind = gl("glBindFramebuffer");
		*(void **)&check = gl("glCheckFramebufferStatus");
		if (!get || !bind || !check)
			return 0;
	}
	int was = 0;
	get(target == GL_READ_FRAMEBUFFER ? GL_READ_FRAMEBUFFER_BINDING : GL_DRAW_FRAMEBUFFER_BINDING, &was);
	bind(target, fb);
	unsigned int r = check(target);
	bind(target, (unsigned int)was);
	if (trace > 0)
		fprintf(stderr, "quest1_angle_egl: glCheckNamedFramebufferStatus(%u, %#x) = %#x\n", fb, target, r);
	return r;
}

// a depth buffer of no stated size: 24 bits
static void q1_glRenderbufferStorage(unsigned int target, unsigned int fmt, int w, int h)
{
	static void (*p)(unsigned int, unsigned int, int, int);
	if (!p && !(*(void **)&p = gl("glRenderbufferStorage")))
		return;
	p(target, fmt == GL_DEPTH_COMPONENT ? GL_DEPTH_COMPONENT24 : fmt, w, h);
}

// the trace of vrclient's copy into the texture it shares with vrcompositor (its functions are ANGLE's own, got by
// name: this one is put in between when tracing), with the state of both framebuffers and the error it left
static void q1_trace_glBlitFramebuffer(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1,
                                       unsigned int mask, unsigned int filter)
{
	static void (*blit)(int, int, int, int, int, int, int, int, unsigned int, unsigned int);
	static unsigned int (*check)(unsigned int);
	static unsigned int (*error)(void);
	static int logged;
	if (!blit) {
		*(void **)&blit = gl("glBlitFramebuffer");
		*(void **)&check = gl("glCheckFramebufferStatus");
		*(void **)&error = gl("glGetError");
	}
	static void (*get)(unsigned int, int *);
	static void (*bind)(unsigned int, unsigned int);
	static void (*readpx)(int, int, int, int, unsigned int, unsigned int, void *);
	if (!get) {
		*(void **)&get = gl("glGetIntegerv");
		*(void **)&bind = gl("glBindFramebuffer");
		*(void **)&readpx = gl("glReadPixels");
	}
	unsigned int before = error(), rd = check(GL_READ_FRAMEBUFFER), dr = check(0x8CA9);
	unsigned char src[4] = {0}, dst[4] = {0};
	int rfb = 0, dfb = 0;
	get(GL_READ_FRAMEBUFFER_BINDING, &rfb);
	get(GL_DRAW_FRAMEBUFFER_BINDING, &dfb);
	readpx((sx0 + sx1) / 2, (sy0 + sy1) / 2, 1, 1, 0x1908, 0x1401, src);
	blit(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
	unsigned int after = error();
	bind(GL_READ_FRAMEBUFFER, (unsigned int)dfb);
	readpx((dx0 + dx1) / 2, (dy0 + dy1) / 2, 1, 1, 0x1908, 0x1401, dst);
	bind(GL_READ_FRAMEBUFFER, (unsigned int)rfb);
	if (logged < 40 || logged % 60 == 0)
		fprintf(stderr, "quest1_angle_egl: middle pixel: source %u,%u,%u,%u, shared texture after the copy %u,%u,%u,%u (%#x)\n",
		        src[0], src[1], src[2], src[3], dst[0], dst[1], dst[2], dst[3], error());
	if (logged++ < 8 || after)
		fprintf(stderr,
		        "quest1_angle_egl: glBlitFramebuffer(%d,%d,%d,%d -> %d,%d,%d,%d, %#x, %#x): read fb %#x, draw fb %#x, "
		        "error before %#x, after %#x\n",
		        sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter, rd, dr, before, after);
}

// The same copy, in strips that each go to the GPU by themselves (quest1_strips.h)
#define GL_COLOR_BUFFER_BIT 0x4000
static void q1_glBlitFramebuffer(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1, unsigned int mask,
                                 unsigned int filter)
{
	static void (*blit)(int, int, int, int, int, int, int, int, unsigned int, unsigned int);
	static void (*flush)(void);
	if (!blit) {
		*(void **)&flush = gl("glFlush");
		*(void **)&blit = gl("glBlitFramebuffer");
	}
	int a0, a1, b0, b1, i = 0;
	const int sw = sx1 > sx0 ? sx1 - sx0 : sx0 - sx1, dw = dx1 > dx0 ? dx1 - dx0 : dx0 - dx1;
	if (mask == GL_COLOR_BUFFER_BIT && sw == dw && sw >= 1024 && flush)
		for (; i < Q1_STRIPS && q1_strip(sy0, sy1, dy0, dy1, i, &a0, &a1, &b0, &b1); i++) {
			blit(sx0, a0, sx1, a1, dx0, b0, dx1, b1, mask, filter);
			flush();
		}
	if (!i)
		blit(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
}

// --- the decoder's frames, with no copy
//
// The client shows a decoded frame through an SDL NV12 texture (two OpenGL textures: Y, and UV sampled as .rg)
// made once per decoder buffer: each plane is a dma-buf image (EGL_LINUX_DMA_BUF_EXT: DRM_FORMAT_R8 for Y,
// DRM_FORMAT_GR88 for UV, its fd, offset and pitch), given to SDL's texture with glEGLImageTargetTexture2DOES.
// Without the EGL extension it copies every frame by CPU (an mmap of the dma-buf, then glTexSubImage2D), which
// does not keep up as soon as anything else runs on the headset.
//
// ANGLE has no dma-buf import on this Vulkan, but it has GL_EXT_memory_object_fd: a plane is imported as an
// OpenGL texture with linear tiling, and that texture is the source of a real ANGLE EGL image (EGL_GL_TEXTURE_2D)
// that the client then gives to SDL. The Adreno blob refuses an ION dma-buf as OPAQUE_FD memory: the Vulkan layer
// imports it again as a gralloc buffer (quest1_dmabuf.c). ANGLE binds the image at offset 0 whatever offset it is
// given, so the plane's offset goes to the layer in a structure of ours chained to ANGLE's VkImageCreateInfo
// (glTexStorageMemFlags2DANGLE takes such a chain), and the layer binds the image there.
// A plane whose rows are not what a linear texture of that width has (pitch beyond width x pixel size: the stream at
// an odd size) is refused: the client then copies by CPU, as before.
#define EGL_EXTENSIONS 0x3055
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_LINUX_DMA_BUF_EXT 0x3270
#define EGL_LINUX_DRM_FOURCC_EXT 0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT 0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT 0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT 0x3274
#define EGL_DMA_BUF_PLANE1_FD_EXT 0x3275
#define EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT 0x3443
#define EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT 0x3444
#define EGL_GL_TEXTURE_2D_KHR 0x30B1
#define EGL_GL_TEXTURE_LEVEL_KHR 0x30BC
#define DRM_FORMAT_R8 0x20203852
#define DRM_FORMAT_GR88 0x38385247
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_BINDING_2D 0x8069
#define GL_R8 0x8229
#define GL_RG8 0x822B
#define GL_TEXTURE_TILING_EXT 0x9580
#define GL_LINEAR_TILING_EXT 0x9585
#define GL_HANDLE_TYPE_OPAQUE_FD_EXT 0x9586

// VK_IMAGE_USAGE_TRANSFER_SRC, TRANSFER_DST, SAMPLED and COLOR_ATTACHMENT
#define VK_USAGE_SAMPLED_COPY_DRAWN 0x17u

// the plane's offset, for the Vulkan layer (quest1_dmabuf.c, same values): it binds the image there
#define QUEST1_STRUCTURE_TYPE_PLANE_OFFSET 0x51310001
struct quest1_plane_offset {
	int sType;
	const void *pNext;
	uint64_t offset;
};

static const char dmabuf_ext[] = "EGL_EXT_image_dma_buf_import";

EXPORT const char *eglQueryString(void *dpy, int name)
{
	static const char *(*p)(void *, int);
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	// one string per display's own (it stays the same for a display); never freed: a caller keeps the pointer (until
	// 2026-12-12 one cached string, freed when another display asked: a use after free with two displays)
	static struct {
		const char *from;
		char *with;
	} made[8];
	if (!p && !(*(void **)&p = real("eglQueryString")))
		return NULL;
	const char *r = p(dpy, name);
	if (name != EGL_EXTENSIONS || !dpy || !r || strstr(r, dmabuf_ext))
		return r;
	const char *out = r;
	pthread_mutex_lock(&lock);
	unsigned i = 0;
	while (i < 8 && made[i].from && made[i].from != r)
		i++;
	if (i < 8 && !made[i].from) {
		char *s;
		if (asprintf(&s, "%s %s", r, dmabuf_ext) >= 0)
			made[i].from = r, made[i].with = s;
	}
	if (i < 8 && made[i].from == r)
		out = made[i].with;
	pthread_mutex_unlock(&lock);
	return out;
}

// the images made here, with the texture that is their source (deleted with the image)
enum { NIMG = 128 };
static struct {
	void *image;
	unsigned int tex;
} imgs[NIMG];
static pthread_mutex_t imgs_lock = PTHREAD_MUTEX_INITIALIZER;

static void *(*real_create_image)(void *, void *, unsigned int, void *, const int *);

static void *import_plane(void *dpy, const int *attr)
{
	long w = 0, h = 0, fourcc = 0, fd = -1, offset = 0, pitch = 0;
	unsigned long long modifier = 0;
	for (int i = 0; attr && attr[i] != EGL_NONE; i += 2) {
		switch (attr[i]) {
		case EGL_WIDTH: w = attr[i + 1]; break;
		case EGL_HEIGHT: h = attr[i + 1]; break;
		case EGL_LINUX_DRM_FOURCC_EXT: fourcc = (unsigned int)attr[i + 1]; break;
		case EGL_DMA_BUF_PLANE0_FD_EXT: fd = attr[i + 1]; break;
		case EGL_DMA_BUF_PLANE0_OFFSET_EXT: offset = (unsigned int)attr[i + 1]; break;
		case EGL_DMA_BUF_PLANE0_PITCH_EXT: pitch = (unsigned int)attr[i + 1]; break;
		case EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT: modifier |= (unsigned int)attr[i + 1]; break;
		case EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT: modifier |= (unsigned long long)(unsigned int)attr[i + 1] << 32; break;
		default:
			if (attr[i] >= EGL_DMA_BUF_PLANE1_FD_EXT && attr[i] <= EGL_DMA_BUF_PLANE1_FD_EXT + 5)
				fourcc = 0; // a second plane: one image for the whole frame, not something made here
			break; // colour space hints: the client's shader does the conversion
		}
	}
	unsigned int fmt = fourcc == DRM_FORMAT_R8 ? GL_R8 : fourcc == DRM_FORMAT_GR88 ? GL_RG8 : 0;
	long bpp = fourcc == DRM_FORMAT_R8 ? 1 : 2;
	off_t size = fd >= 0 ? lseek(fd, 0, SEEK_END) : -1;
	void *ctx = ((void *(*)(void))real("eglGetCurrentContext"))();
	if (!fmt || w <= 0 || h <= 0 || pitch != w * bpp || modifier || size < offset + pitch * h || !ctx) {
		if (trace)
			fprintf(stderr, "quest1_angle_egl: dma-buf image %ldx%ld %.4s, pitch %ld, offset %ld, %lld bytes: not made\n",
			        w, h, (const char *)&fourcc, pitch, offset, (long long)size);
		return NULL;
	}

	static void (*create_mo)(int, unsigned int *), (*delete_mo)(int, const unsigned int *);
	static void (*import_fd)(unsigned int, uint64_t, unsigned int, int);
	static void (*storage)(unsigned int, int, unsigned int, int, int, unsigned int, uint64_t, unsigned int,
	                       unsigned int, const void *);
	static void (*gen)(int, unsigned int *), (*del)(int, const unsigned int *), (*bind)(unsigned int, unsigned int);
	static void (*param)(unsigned int, unsigned int, int), (*get)(unsigned int, int *);
	static unsigned int (*error)(void);
	if (!storage) {
		*(void **)&create_mo = gl("glCreateMemoryObjectsEXT");
		*(void **)&delete_mo = gl("glDeleteMemoryObjectsEXT");
		*(void **)&import_fd = gl("glImportMemoryFdEXT");
		*(void **)&gen = gl("glGenTextures");
		*(void **)&del = gl("glDeleteTextures");
		*(void **)&bind = gl("glBindTexture");
		*(void **)&param = gl("glTexParameteri");
		*(void **)&get = gl("glGetIntegerv");
		*(void **)&error = gl("glGetError");
		*(void **)&storage = gl("glTexStorageMemFlags2DANGLE");
	}
	if (!create_mo || !delete_mo || !import_fd || !gen || !del || !bind || !param || !get || !error || !storage)
		return NULL;
	int dfd = fcntl((int)fd, F_DUPFD_CLOEXEC, 0); // the import owns the fd it is given
	if (dfd < 0)
		return NULL;
	unsigned int mo = 0, tex = 0, before = error();
	int was = 0;
	get(GL_TEXTURE_BINDING_2D, &was);
	create_mo(1, &mo);
	import_fd(mo, (uint64_t)size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, dfd);
	unsigned int refused = error();
	if (refused)
		close(dfd); // only an import that worked owns it
	gen(1, &tex);
	bind(GL_TEXTURE_2D, tex);
	param(GL_TEXTURE_2D, GL_TEXTURE_TILING_EXT, GL_LINEAR_TILING_EXT);
	// sampled, copied, and drawn into (a framebuffer on it is complete: it can be read back)
	struct quest1_plane_offset plane = {QUEST1_STRUCTURE_TYPE_PLANE_OFFSET, NULL, (uint64_t)offset};
	storage(GL_TEXTURE_2D, 1, fmt, (int)w, (int)h, mo, 0, 0, VK_USAGE_SAMPLED_COPY_DRAWN, &plane);
	unsigned int err = error();
	if (refused)
		err = refused;
	bind(GL_TEXTURE_2D, (unsigned int)was);
	delete_mo(1, &mo); // the texture keeps the memory
	void *img = NULL;
	if (!err) {
		static const int level0[] = {EGL_GL_TEXTURE_LEVEL_KHR, 0, EGL_NONE};
		img = real_create_image(dpy, ctx, EGL_GL_TEXTURE_2D_KHR, (void *)(uintptr_t)tex, level0);
	}
	if (img) {
		pthread_mutex_lock(&imgs_lock);
		int i = 0;
		while (i < NIMG && imgs[i].image)
			i++;
		if (i < NIMG)
			imgs[i].image = img, imgs[i].tex = tex;
		pthread_mutex_unlock(&imgs_lock);
		if (i == NIMG)
			fprintf(stderr, "quest1_angle_egl: more than %d dma-buf images: a texture will stay\n", NIMG);
	} else {
		del(1, &tex);
	}
	if (trace || !img)
		fprintf(stderr, "quest1_angle_egl: dma-buf image %ldx%ld %.4s, pitch %ld, offset %ld: %p (OpenGL error %#x%s)\n",
		        w, h, (const char *)&fourcc, pitch, offset, img, err, before ? ", one was pending before" : "");
	return img;
}

EXPORT void *eglCreateImageKHR(void *dpy, void *ctx, unsigned int target, void *buffer, const int *attr)
{
	if (!real_create_image && !(*(void **)&real_create_image = real("eglCreateImageKHR")))
		return NULL;
	if (target == EGL_LINUX_DMA_BUF_EXT)
		return import_plane(dpy, attr);
	return real_create_image(dpy, ctx, target, buffer, attr);
}

EXPORT unsigned int eglDestroyImageKHR(void *dpy, void *img)
{
	static unsigned int (*p)(void *, void *);
	if (!p && !(*(void **)&p = real("eglDestroyImageKHR")))
		return 0;
	unsigned int r = p(dpy, img), tex = 0;
	pthread_mutex_lock(&imgs_lock);
	for (int i = 0; img && i < NIMG; i++)
		if (imgs[i].image == img) {
			tex = imgs[i].tex;
			imgs[i].image = NULL;
		}
	pthread_mutex_unlock(&imgs_lock);
	static void (*del)(int, const unsigned int *);
	if (tex && ((void *(*)(void))real("eglGetCurrentContext"))() && (del || (*(void **)&del = gl("glDeleteTextures"))))
		del(1, &tex);
	return r;
}

// Steam's browser process (QUEST1_ANGLE_BGRA_TEX, quest1_streamclient.c) makes each VR overlay texture RGBA
// (glTexImage2D with no pixels) and fills it with CEF's BGRA pixels (glTexSubImage2D): desktop OpenGL converts them,
// OpenGL ES refuses them (GL_INVALID_OPERATION, nothing uploaded). Such a texture is made BGRA
// (GL_EXT_texture_format_BGRA8888) instead: the same bytes, read as RGBA by whoever samples or blits it (vrclient).
// libquest1_memtrim.so (src/memtrim/quest1_overlayupload.c, for Mesa's llvmpipe) already turns the format of that
// glTexImage2D into GL_BGRA: still RGBA storage, which OpenGL ES refuses too, so both formats are taken.
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_BGRA_EXT 0x80E1
#define GL_UNSIGNED_BYTE 0x1401
static void q1_glTexImage2D_bgra(unsigned int target, int level, int ifmt, int w, int h, int border, unsigned int fmt,
                                 unsigned int type, const void *px)
{
	static void (*p)(unsigned int, int, int, int, int, int, unsigned int, unsigned int, const void *);
	if (!p && !(*(void **)&p = gl("glTexImage2D")))
		return;
	if (target == GL_TEXTURE_2D && !px && (ifmt == GL_RGBA || ifmt == GL_RGBA8) &&
	    (fmt == GL_RGBA || fmt == GL_BGRA_EXT) && type == GL_UNSIGNED_BYTE)
		ifmt = GL_BGRA_EXT, fmt = GL_BGRA_EXT;
	p(target, level, ifmt, w, h, border, fmt, type, px);
}

// ... and each frame's pixels go in in strips too (quest1_strips.h): the 8 MB at once held the GPU as long as the copy after it.
#define GL_UNPACK_ROW_LENGTH 0x0CF2
static void q1_glTexSubImage2D(unsigned int target, int level, int x, int y, int w, int h, unsigned int fmt, unsigned int type,
                               const void *px)
{
	static void (*p)(unsigned int, int, int, int, int, int, unsigned int, unsigned int, const void *);
	static void (*get)(unsigned int, int *);
	static void (*flush)(void);
	if (!p) {
		*(void **)&get = gl("glGetIntegerv");
		*(void **)&flush = gl("glFlush");
		if (!(*(void **)&p = gl("glTexSubImage2D")))
			return;
	}
	int i = 0;
	if (target == GL_TEXTURE_2D && w >= 1024 && type == GL_UNSIGNED_BYTE && (fmt == GL_RGBA || fmt == GL_BGRA_EXT) && px && get && flush) {
		int row = 0, a0, a1, b0, b1;
		get(GL_UNPACK_ROW_LENGTH, &row);
		const size_t stride = (size_t)(row > 0 ? row : w) * 4;
		for (; i < Q1_STRIPS && q1_strip(0, h, y, y + h, i, &a0, &a1, &b0, &b1); i++) {
			p(target, level, x, b0, w, b1 - b0, fmt, type, (const char *)px + (size_t)a0 * stride);
			flush();
		}
	}
	if (!i)
		p(target, level, x, y, w, h, fmt, type, px);
}

// vrclient imports the texture it shares with vrcompositor (vrcompositor allocates it and exports its memory as an
// OPAQUE_FD) with glTexStorageMem2DEXT. Two things are changed there.
//
// The layout. An importer must make its image with the parameters of the exporter's, or the two disagree on where the
// pixels are. vrcompositor makes R8G8B8A8_SRGB images with usage TRANSFER_SRC|TRANSFER_DST|SAMPLED|COLOR_ATTACHMENT
// and no flag, which the Adreno driver compresses (UBWC: 11318092 bytes for 1920x1080 with its mips, aligned to
// 4096). From glTexStorageMem2DEXT ANGLE makes its image with every usage the format allows, STORAGE included, and
// MUTABLE_FORMAT with no list of the formats it will view it as (this driver has no VK_KHR_image_format_list for
// ANGLE): either one turns the compression off (11066892 bytes, aligned to 64; measured 2026-12-15 by the driver's
// memory requirements of each combination). ANGLE then wrote plain pixels where vrcompositor reads compressed
// blocks and their metadata: Steam's GPU contexts hung on the low-priority ring 5-15 minutes into each run of the
// browser on ANGLE (2026-11-16, 2026-12-15, "Wait for global ctx ... error=-110"), and the fault recovery took
// Monado's context down once (docs/steam-gpu.md). So the import goes through glTexStorageMemFlags2DANGLE
// (GL_ANGLE_memory_object_flags): every usage but STORAGE, and MUTABLE_FORMAT with the list of the two formats ANGLE
// views such an image as (its UNORM and sRGB forms): the driver's layout is then the exporter's.
//
// The colour, in Steam's browser. vrclient makes that texture sRGB (GL_SRGB8_ALPHA8) and copies the app's texture
// into it with glBlitFramebuffer. Desktop OpenGL copies the bytes as they are (GL_FRAMEBUFFER_SRGB off); OpenGL ES
// always encodes into an sRGB target, so the app's pixels, already sRGB, were encoded twice: Steam's VR pages came out
// washed out (2026-12-02, browser on ANGLE). In the browser (QUEST1_ANGLE_SRGB_RAW, quest1_streamclient.c) the shared
// texture is taken as RGBA8 instead: the same bytes, copied as they are, and vrcompositor still reads them as sRGB
// (the same layout: the format does not change it, measured as above).
#define GL_SRGB8_ALPHA8 0x8C43
#define VK_FORMAT_R8G8B8A8_UNORM 37
#define VK_FORMAT_R8G8B8A8_SRGB 43
#define VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT 0x8
// TRANSFER_SRC | TRANSFER_DST | SAMPLED | COLOR_ATTACHMENT | INPUT_ATTACHMENT: no STORAGE
#define Q1_IMPORT_USAGE 0x97u
struct q1_format_list { // VkImageFormatListCreateInfo, without the Vulkan headers
	int sType;          // VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO
	const void *pNext;
	uint32_t viewFormatCount;
	const int *pViewFormats;
};
static void q1_glTexStorageMem2DEXT(unsigned int target, int levels, unsigned int ifmt, int w, int h, unsigned int mem,
                                    uint64_t offset)
{
	static void (*p)(unsigned int, int, unsigned int, int, int, unsigned int, uint64_t);
	static void (*pf)(unsigned int, int, unsigned int, int, int, unsigned int, uint64_t, unsigned int, unsigned int,
	                  const void *);
	static int srgb_raw = -1;
	if (srgb_raw < 0) {
		srgb_raw = getenv("QUEST1_ANGLE_SRGB_RAW") != NULL;
		*(void **)&p = gl("glTexStorageMem2DEXT");
		*(void **)&pf = gl("glTexStorageMemFlags2DANGLE");
		if (!pf)
			fprintf(stderr, "quest1_angle_egl: no glTexStorageMemFlags2DANGLE: shared textures imported as ANGLE "
			                "likes, maybe in another layout than their exporter's\n");
	}
	if (ifmt == GL_SRGB8_ALPHA8 && srgb_raw)
		ifmt = GL_RGBA8;
	if (pf && (ifmt == GL_RGBA8 || ifmt == GL_SRGB8_ALPHA8)) {
		static const int unorm_first[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
		static const int srgb_first[2] = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM};
		struct q1_format_list list = {1000147000, NULL, 2, ifmt == GL_RGBA8 ? unorm_first : srgb_first};
		pf(target, levels, ifmt, w, h, mem, offset, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, Q1_IMPORT_USAGE, &list);
		return;
	}
	if (p)
		p(target, levels, ifmt, w, h, mem, offset);
}

static void *tex_image_lookup(const char *name)
{
	return getenv("QUEST1_ANGLE_BGRA_TEX") ? (void *)q1_glTexImage2D_bgra : gl(name);
}

EXPORT void *eglGetProcAddress(const char *name)
{
	if (!strncmp(name, "glX", 3)) { // (above: Steam's desktop compositor)
		if (!strcmp(name, "glXQueryVersion"))
			return (void *)glXQueryVersion;
		if (!strcmp(name, "glXQueryExtensionsString"))
			return (void *)glXQueryExtensionsString;
		if (!strcmp(name, "glXGetProcAddress") || !strcmp(name, "glXGetProcAddressARB"))
			return !strcmp(name, "glXGetProcAddress") ? (void *)glXGetProcAddress : (void *)glXGetProcAddressARB;
		return (void *)glx_fail;
	}
	if (!strcmp(name, "glTexImage2D"))
		return tex_image_lookup(name);
	if (!strcmp(name, "glTexSubImage2D") && getenv("QUEST1_ANGLE_BGRA_TEX") && gl(name))
		return (void *)q1_glTexSubImage2D;
	if (!strcmp(name, "glTexStorageMem2DEXT"))
		return (void *)q1_glTexStorageMem2DEXT;
	// vrclient asks for "pglFramebufferRenderbuffer" (its own name for the pointer): the function meant
	if (!strcmp(name, "pglFramebufferRenderbuffer"))
		name++;
	if (!strcmp(name, "eglCreateImageKHR"))
		return (void *)eglCreateImageKHR;
	if (!strcmp(name, "eglDestroyImageKHR"))
		return (void *)eglDestroyImageKHR;
	if (!strcmp(name, "eglQueryString"))
		return (void *)eglQueryString;
	// GL_EXT_semaphore(_fd): not given. vrclient (2.19.3, CVRSharedGLTexture) uses its GL/Vulkan semaphores only when
	// all seven functions are found; its Vulkan semaphore is a binary one exported as an OPAQUE_FD, which the Adreno
	// blob (and the compat layer, timeline semaphores only) cannot export: the first frame's attempt always failed
	// ("Failed to get cross-process semaphore FD -1000072003 ... falling back to glFinish()"). That failure pushes a
	// null entry into the texture's in-flight list, and the texture's destructor dereferences it: Steam's browser
	// process crashed in VR_Shutdown at every SteamVR restart (2026-12-15, 8 times that day; not with llvmpipe, where
	// vrclient takes its CPU readback path). Without these functions vrclient takes the glFinish() path from the start,
	// which is what every frame after the first already did.
	if (!strncmp(name, "gl", 2) && strstr(name, "Semaphore") && !strcmp(name + strlen(name) - 3, "EXT"))
		return NULL;
	void *p = !strcmp(name, "glRenderbufferStorage") ? (void *)q1_glRenderbufferStorage : gl(name);
	if (p && trace > 0 && !strcmp(name, "glBlitFramebuffer"))
		p = (void *)q1_trace_glBlitFramebuffer;
	else if (p && !strcmp(name, "glBlitFramebuffer"))
		p = (void *)q1_glBlitFramebuffer;
	if (!p && !strcmp(name, "glCheckNamedFramebufferStatus"))
		p = (void *)q1_glCheckNamedFramebufferStatus;
	// desktop OpenGL's ARB names of what OpenGL ES has in core (the client's frame import asks for
	// glActiveTextureARB, and calls it even when it was not found)
	size_t len = strlen(name);
	if (!p && len > 5 && len < 96 && !strcmp(name + len - 3, "ARB")) {
		char core[96];
		memcpy(core, name, len - 3);
		core[len - 3] = 0;
		p = gl(core);
	}
	if (!p || trace > 0)
		fprintf(stderr, "quest1_angle_egl: eglGetProcAddress(%s) = %p\n", name, p);
	return p;
}
