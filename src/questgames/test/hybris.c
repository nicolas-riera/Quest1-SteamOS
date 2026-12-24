// libhybris' three calls, for the PC: "Android's" driver is Mesa's software one. That one has no fences as descriptors without a GPU's
// kernel driver, so they are played: everything drawn is finished, and a descriptor of nothing says so.
#include <dlfcn.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

static void *gl(const char *name) { return dlsym(dlopen("libGLESv2.so.2", RTLD_NOW), name); }
static void *egl(const char *name) { return dlsym(dlopen("libEGL.so.1", RTLD_NOW), name); }

static const char *query_string(void *display, int name)
{
	static char all[8192];
	const char *(*real)(void *, int) = (const char *(*)(void *, int))egl("eglQueryString");
	const char *s = real(display, name);
	if (name != 0x3055 /* EGL_EXTENSIONS */ || !s || !display)
		return s;
	strncpy(all, s, sizeof(all) - 64);
	return strcat(all, " EGL_ANDROID_native_fence_sync EGL_KHR_fence_sync EGL_KHR_wait_sync");
}
static void *create_sync(void *display, unsigned type, const int *attributes)
{
	(void)display;
	if (type != 0x3144 /* EGL_SYNC_NATIVE_FENCE_ANDROID */)
		return NULL;
	if (attributes && attributes[0] == 0x3145 /* ..._FENCE_FD_ANDROID */)
		close(attributes[1]); // it is the sync's now
	return (void *)1;
}
static unsigned destroy_sync(void *display, void *sync) { return display && sync; }
static int wait_sync(void *display, void *sync, int flags) { return display && sync && !flags; }
static int dup_fence(void *display, void *sync)
{
	(void)display, (void)sync;
	((void (*)(void))gl("glFinish"))();
	return open("/dev/null", O_RDONLY | O_CLOEXEC);
}

void *android_dlopen(const char *name, int flags)
{
	return dlopen(strstr(name, "EGL") ? "libEGL.so.1" : "libGLESv2.so.2", flags);
}
void *android_dlsym(void *library, const char *name)
{
	static const struct { const char *name; void *f; } played[] = {
	    {"eglQueryString", (void *)query_string}, {"eglCreateSyncKHR", (void *)create_sync},
	    {"eglDestroySyncKHR", (void *)destroy_sync}, {"eglWaitSyncKHR", (void *)wait_sync},
	    {"eglDupNativeFenceFDANDROID", (void *)dup_fence}};
	for (size_t i = 0; i < sizeof(played) / sizeof(*played); i++)
		if (!strcmp(name, played[i].name))
			return played[i].f;
	return dlsym(library, name);
}
char *android_dlerror(void) { return dlerror(); }
