// Part of libquest1_memtrim.so: Steam's VR pages uploaded to their overlay texture without a pixel swizzle.
//
// Found 2026-12-03 (docs/performance.md, "Steam's VR page: the browser's upload swizzled every pixel"). For each frame of
// a page shown in a SteamVR overlay, steamwebhelper's browser process (CefRenderWidgetHostViewOSR::OnPaint, Chromium
// trace over CDP) uploads the whole 1920x1080 frame into an OpenGL texture on Mesa llvmpipe: glTexSubImage2D(...,
// GL_BGRA, GL_UNSIGNED_BYTE, pixels) (steamwebhelper 0x246c30). The texture was made by glTexImage2D(GL_TEXTURE_2D, 0,
// GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL) (0x246a2c). Mesa picks the storage of an unsized internal format
// from the format and type given there, so the texture is R8G8B8A8 and every upload goes through Mesa's generic
// per-byte swizzle loop (libgallium 0x3b6568-0x3b6598, 35-40 % of the browser process's CPU samples). OnPaint took
// 55 ms, at most 12.8 a second reached the overlay while the page itself drew ~20 frames a second, and Chromium dropped
// the rest.
//
// steamwebhelper gets its OpenGL functions from SDL_GL_GetProcAddress (SDL3, a shared library): that call is wrapped
// here, and the glTexImage2D it returns gives such a texture GL_BGRA as the pixel format of its (absent) data. OpenGL
// sees the same texture (internal format GL_RGBA, no data); Mesa stores it as B8G8R8A8, and the BGRA uploads become
// plain copies. Readers of the texture (vrclient's blit into the texture it shares with vrcompositor) sample RGBA as
// before. Valve's binary is not changed; only the browser process of steamwebhelper is concerned.
#define GL_TEXTURE_2D 0x0DE1
#define GL_UNSIGNED_BYTE 0x1401
#define GL_RGBA 0x1908
#define GL_BGRA 0x80E1

typedef void (*teximage2d_fn)(unsigned target, int level, int internal, int width, int height, int border,
                              unsigned format, unsigned type, const void *pixels);
typedef void *(*getprocaddress_fn)(const char *name);

static int overlayupload_on;       // steamwebhelper's browser process
static teximage2d_fn real_teximage2d; // Mesa's, as SDL returned it

static void teximage2d(unsigned target, int level, int internal, int width, int height, int border, unsigned format,
                       unsigned type, const void *pixels)
{
	if (target == GL_TEXTURE_2D && internal == GL_RGBA && format == GL_RGBA && type == GL_UNSIGNED_BYTE && !pixels)
		format = GL_BGRA;
	real_teximage2d(target, level, internal, width, height, border, format, type, pixels);
}

__attribute__((visibility("default"))) void *SDL_GL_GetProcAddress(const char *name)
{
	static getprocaddress_fn real;
	if (!real) {
		real = (getprocaddress_fn)dlvsym(RTLD_NEXT, "SDL_GL_GetProcAddress", "SDL3_0.0.0");
		if (!real)
			real = (getprocaddress_fn)dlsym(RTLD_NEXT, "SDL_GL_GetProcAddress");
		// The Steam client itself gets libSDL3 through steamui.so, which it dlopens: SDL is then in steamui's local
		// scope, not in the global one RTLD_NEXT searches, while steamui's calls still bind to this preloaded
		// definition. Returning NULL there left Steam with no OpenGL functions at all, and Remote Play's spectator
		// (Steam's VR capture, CVRStreamThread) never made a frame nor an encoder, then crashed at the session's end
		// calling one (user, 2026-12-04: "infinite loading on the PC").
		if (!real) {
			void *h = dlopen("libSDL3.so.0", RTLD_LAZY | RTLD_NOLOAD);
			if (h) {
				real = (getprocaddress_fn)dlvsym(h, "SDL_GL_GetProcAddress", "SDL3_0.0.0");
				if (!real)
					real = (getprocaddress_fn)dlsym(h, "SDL_GL_GetProcAddress");
				dlclose(h);
			}
		}
		if (!real)
			return NULL;
	}
	void *p = real(name);
	if (overlayupload_on && p && name && strcmp(name, "glTexImage2D") == 0) {
		real_teximage2d = (teximage2d_fn)p;
		return (void *)teximage2d;
	}
	// elsewhere (the Steam client): libquest1_rpspectator.so may take its draws while the spectator view streams
	// (quest1_overlayview.c, "Steam's own OpenGL work on the view, skipped")
	static void *(*spect_hook)(const char *, void *);
	static int spect_looked;
	if (!overlayupload_on && !spect_looked) {
		*(void **)&spect_hook = dlsym(RTLD_DEFAULT, "quest1_rpspectator_gl_proc");
		spect_looked = 1;
	}
	return spect_hook ? spect_hook(name, p) : p;
}
