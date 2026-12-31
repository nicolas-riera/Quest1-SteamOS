/*
 * Swaps five frames 300 ms apart, as a program that draws only when something changed, and reads the window after each: the frame
 * just swapped has to be there. Three times over, with the display closed in between: no buffer and no file may stay.
 * With fakekgsl.c, which says how to run it.
 */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>

static int open_files(void)
{
	int n = 0;
	DIR *d = opendir("/proc/self/fd");
	while (readdir(d))
		n++;
	closedir(d);
	return n;
}

int main(void)
{
	const unsigned *submits = dlsym(RTLD_DEFAULT, "fake_submits");
	const int *live = dlsym(RTLD_DEFAULT, "fake_live"), *missing = dlsym(RTLD_DEFAULT, "fake_missing");
	Display *d = XOpenDisplay(NULL);
	if (!d || !submits) {
		fprintf(stderr, "needs an X server and fakekgsl.c preloaded\n");
		return 2;
	}
	Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 640, 480, 0, 0, 0);
	XMapWindow(d, w);
	XSync(d, False);

	int bad = 0, files = 0;
	for (int round = 0; round < 3; round++) {
		static const EGLint want[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
		static const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
		EGLDisplay e = eglGetDisplay(d);
		EGLConfig c;
		EGLint n;
		if (!eglInitialize(e, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(e, want, &c, 1, &n) || !n) {
			fprintf(stderr, "no EGL display\n");
			return 2;
		}
		EGLSurface s = eglCreateWindowSurface(e, c, w, NULL);
		EGLContext x = eglCreateContext(e, c, NULL, es2);
		eglMakeCurrent(e, s, s, x);
		if (!round)
			printf("%s\n", glGetString(GL_RENDERER));
		for (int i = 0; i < 5; i++) {
			unsigned before = *submits;
			glClearColor(0, 0, 0, 1);
			glClear(GL_COLOR_BUFFER_BIT);
			eglSwapBuffers(e, s);
			XSync(d, False);
			usleep(300000);
			XImage *im = XGetImage(d, w, 0, 0, 640, 480, AllPlanes, ZPixmap);
			unsigned first = XGetPixel(im, 0, 0) & 0xffffff, last = XGetPixel(im, 639, 479) & 0xffffff;
			XDestroyImage(im);
			int ok = *submits > before && first == *submits && last == *submits;
			printf("swap %d: the window shows submit %u, the last one is %u%s\n", i + 1, first, *submits,
			       ok ? "" : *submits == before ? "  <-- this frame was not even submitted" : "  <-- another frame");
			bad += !ok;
		}
		eglMakeCurrent(e, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		eglDestroySurface(e, s);
		eglDestroyContext(e, x);
		eglTerminate(e);
		n = open_files();
		printf("closed: %d buffers left, %d files open, %d streams from freed buffers\n", *live, n, *missing);
		bad += *live || *missing || (round && n > files);
		files = n;
	}
	printf("%d faults\n", bad);
	return bad != 0;
}
