// quest1_streamclient: part of libquest1_v4l2.so, for Steam's stream client (Steam Link: a PC's game on the headset).
//
// streaming_client draws with SDL (its OpenVR video driver: the picture is a SteamVR overlay) on OpenGL, and
// vrclient shares that OpenGL texture with vrcompositor through GL_EXT_memory_object_fd, with no fallback: on the
// OpenGL it finds by itself here (Mesa's llvmpipe, on the CPU) it stops on
//   ASSERT "s_OpenGLFunctions.pGetUnsignedBytevEXT != nullptr" at sharedresource_linux.cpp:208
// Steam ships ANGLE (libEGL.so and libGLESv2.so next to the client: OpenGL ES on Vulkan, what its own browser
// draws with), and on the Adreno's Vulkan ANGLE has GL_EXT_memory_object_fd and GL_EXT_semaphore_fd.
//
// So the client, and no other process, gets libquest1_angle_egl.so as its libEGL.so.1 and libGL.so.1: the client
// starts itself again once with /usr/local/lib/quest1-streamclient first in its library path. Nothing of Valve's
// is changed.
//
// Its libopenvr_api.so there is libquest1_streamovr.so (quest1_streamovr.c: vrcompositor 2.19.3 frees a texture twice
// when a dashboard overlay is destroyed, and SDL destroys the stream's overlay as the client quits). The client finds
// that name through the library path for its own calls, but hands SDL an absolute path (the SDL_OPENVR_LIBRARY hint,
// set at normal priority): the same variable in the environment comes first (SDL 3 hints), so SDL loads it too.
//
// Steam's browser process (steamwebhelper without --type=) is the other one. It draws nothing itself, but hands each
// paint of Steam's VR pages to SteamVR as an OpenGL texture (SDL3 context on a hidden 1x1 window, glTexSubImage2D of
// CEF's BGRA frame, IVROverlay::SetOverlayTexture). On the OpenGL it finds by itself (Mesa's llvmpipe), vrclient
// cannot share that texture with vrcompositor (steam.service hides llvmpipe's GL_EXT_memory_object) and falls back to
// a blit and a glGetTexImage into shared memory, on llvmpipe's threads (docs/steam-gpu.md). On ANGLE it takes its GPU
// path, as for the stream client. QUEST1_STEAM_BROWSER_ANGLE=0 in steam.service's environment keeps llvmpipe.
// Its GPU work then runs next to vrcompositor's, not on the low ring of Steam's GPU process (quest1_compat_device.c).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <libgen.h>
#include <stdbool.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GLDIR "/usr/local/lib/quest1-streamclient"
// the browser's own: the stream client's directory also has a libdrm.so.2 and a libopenvr_api.so of ours, which
// libcef can't link with ("undefined symbol: drmPrimeHandleToFD") and the browser does not need
#define GLDIR_BROWSER "/usr/local/lib/quest1-steambrowser"

__attribute__((constructor)) static void quest1_streamclient_init(int argc, char **argv, char **envp)
{
	(void)envp;
	char exe[PATH_MAX], dir[PATH_MAX], lib[PATH_MAX + 32];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (n <= 0)
		return;
	exe[n] = 0;
	const char *base = strrchr(exe, '/');
	if (!base || getenv("QUEST1_ANGLE_EGL"))
		return;
	bool browser = false;
	if (!strcmp(base + 1, "steamwebhelper")) {
		const char *on = getenv("QUEST1_STEAM_BROWSER_ANGLE");
		if (on && !strcmp(on, "0"))
			return;
		for (int i = 1; i < argc; i++)
			if (!strncmp(argv[i], "--type=", 7))
				return; // Chromium's own processes: ANGLE already, through Chromium
		browser = true;
	} else if (strcmp(base + 1, "streaming_client") != 0)
		return;
	const char *gldir = browser ? GLDIR_BROWSER : GLDIR;
	char egl1[PATH_MAX], gl1[PATH_MAX];
	snprintf(egl1, sizeof(egl1), "%s/libEGL.so.1", gldir);
	snprintf(gl1, sizeof(gl1), "%s/libGL.so.1", gldir);
	strcpy(dir, exe);
	snprintf(lib, sizeof(lib), "%s/libEGL.so", dirname(dir));
	if (access(lib, R_OK) != 0 || access(egl1, R_OK) != 0 || access(gl1, R_OK) != 0)
		return;
	setenv("QUEST1_ANGLE_EGL", lib, 1);
	setenv("ANGLE_DEFAULT_PLATFORM", "vulkan", 1);
	if (browser) {
		// GLX has no ANGLE behind it: SDL makes its context through EGL
		setenv("SDL_VIDEO_FORCE_EGL", "1", 1);
		// OpenGL ES refuses CEF's BGRA pixels into the RGBA textures the browser makes (quest1_angle_egl.c)
		setenv("QUEST1_ANGLE_BGRA_TEX", "1", 1);
		// vrclient copies each paint upside down into the texture it shares with vrcompositor (glBlitFramebuffer with
		// the rows reversed), and the Adreno driver's flipped vkCmdBlitImage is wrong (the panel came out flat grey,
		// 2026-11-16): ANGLE draws that copy instead, as in Chromium's GPU process (steam-webhelper-gpu)
		setenv("ANGLE_FEATURE_OVERRIDES_ENABLED", "disableFlippingBlitWithCommand", 1);
		// vrclient's sRGB texture filled with the bytes as they are (quest1_angle_egl.c; washed out otherwise)
		setenv("QUEST1_ANGLE_SRGB_RAW", "1", 1);
		// freed device memory of 1 MB and more kept for the next allocation (quest1_vkshim.c), as in the GPU process:
		// ANGLE frees the buffers of its uploads about once a frame and allocates them again, zeroed and cache-flushed
		// by the kernel each time (perf: __dma_flush_range, memset, page faults). 2026-12-15, the page animated:
		// the browser 45-47 -> 27-28 % of a core.
		setenv("QUEST1_VKSHIM_MEM_CACHE", "1", 1);
	} else
		setenv("SDL_RENDER_DRIVER", "opengles2", 1); // SDL's renderer on that context
	// the Adreno driver's dynamic vertex-binding stride draws nothing: without this every draw of the client is
	// lost with no error (a clear still works), and the stream's window is transparent
	setenv("ANGLE_FEATURE_OVERRIDES_DISABLED", "supportsExtendedDynamicState", 1);
	if (!browser && access(GLDIR "/libopenvr_api.so", R_OK) == 0)
		setenv("SDL_OPENVR_LIBRARY", GLDIR "/libopenvr_api.so", 1);
	const char *old = getenv("LD_LIBRARY_PATH");
	char *path;
	if (asprintf(&path, "%s%s%s", gldir, old ? ":" : "", old ? old : "") < 0)
		return;
	setenv("LD_LIBRARY_PATH", path, 1);
	const char *who = browser ? "Steam's browser" : "stream client";
	fprintf(stderr, "quest1_v4l2: %s: OpenGL from ANGLE (%s)\n", who, lib);
	execv(exe, argv);
	fprintf(stderr, "quest1_v4l2: %s: could not start again\n", who);
}

// The client takes its window's icon away (SDL_SetWindowIcon with none, right after it let go of the mouse), and SDL's
// OpenVR video driver reads the icon's size without looking whether there is one: SIGSEGV on the client's main thread
// (2026-12-23 01:06, a 2D stream; read in the core dump, SDL 3.4.0 as Steam ships it). A dashboard overlay without a new icon
// keeps the one it has, so that call does nothing here. Every other call, and every other program's, goes to SDL.
__attribute__((visibility("default"))) bool SDL_SetWindowIcon(void *window, void *icon)
{
	if (!icon && !strcmp(program_invocation_short_name, "streaming_client"))
		return true;
	bool (*real)(void *, void *);
	*(void **)&real = dlsym(RTLD_NEXT, "SDL_SetWindowIcon");
	if (!real) { // SDL opened by the program itself, out of the usual search
		void *sdl = dlopen("libSDL3.so.0", RTLD_LAZY | RTLD_NOLOAD);
		*(void **)&real = sdl ? dlsym(sdl, "SDL_SetWindowIcon") : NULL;
	}
	return real && real(window, icon);
}
