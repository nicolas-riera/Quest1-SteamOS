// What vrserver does as Steam ends, with a steamclient.so of our own: one thread is inside it while another closes it.
// Run with libquest1_steamhold.so's dlclose linked in; built with -DPLAIN (glibc's dlclose) the call returns into nothing.
//   gcc test_steamhold.c -ldl -lpthread && ./a.out
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#ifndef PLAIN
#include "steamhold.c"
#else
#include <dlfcn.h>
#include <string.h>
#include <unistd.h>
#endif
#include <pthread.h>

static int (*in_client)(void);

static void *main_loop(void *arg)
{
	(void)arg;
	return in_client() == 42 ? (void *)1 : NULL; // 60 ms in the library
}

static int *object;

static void *last_use(void *arg)
{
	(void)arg;
	usleep(60000);
	return *object == 42 ? (void *)1 : NULL;
}

static int mapped(const char *name)
{
	char line[512];
	int n = 0;
	FILE *f = fopen("/proc/self/maps", "r");
	while (fgets(line, sizeof(line), f))
		n += strstr(line, name) != NULL;
	fclose(f);
	return n > 0;
}

static void *build(const char *dir, const char *name)
{
	char cmd[512], path[300];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	snprintf(cmd, sizeof(cmd), "echo '#include <unistd.h>\nint work(void) { usleep(60000); return 42; }' |"
	         " cc -xc -shared -fPIC -o %s -", path);
	assert(system(cmd) == 0);
	return dlopen(path, RTLD_NOW);
}

int main(void)
{
	char dir[] = "/tmp/steamholdXXXXXX";
	assert(mkdtemp(dir));
	void *client = build(dir, "steamclient.so"), *other = build(dir, "other.so");
	assert(client && other);

	in_client = (int (*)(void))dlsym(client, "work");
	pthread_t t;
	void *ok;
	pthread_create(&t, NULL, main_loop, NULL);
	usleep(30000);
	assert(dlclose(client) == 0); // SteamAPI_Shutdown's
	pthread_join(t, &ok);
	assert(ok);
	assert(!mapped("/steamclient.so")); // gone once dlclose returns: the next dlopen gets a fresh library, not this one

	assert(dlclose(other) == 0);
	assert(!mapped("/other.so"));

#ifndef PLAIN
	// and what the library handed out: the main thread is about to use it as another thread shuts Steam down
	char make[600], path[300];
	snprintf(path, sizeof(path), "%s/libsteam_api.so", dir);
	snprintf(make, sizeof(make), "echo 'int object = 42; void SteamAPI_Shutdown(void) { object = 0; }' | cc -xc -shared -fPIC -o %s -", path);
	assert(system(make) == 0);
	void *api = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
	assert(api);
	object = dlsym(api, "object");
	assert(*object == 42);
	assert(pthread_create(&t, NULL, last_use, NULL) == 0);
	SteamAPI_Shutdown();
	assert(*object == 0); // it is shut down all the same, by the time the call returns
	pthread_join(t, &ok);
	assert(ok);
#endif

	char cmd[300];
	snprintf(cmd, sizeof(cmd), "rm -r %s", dir);
	assert(system(cmd) == 0);
	puts("ok");
	return 0;
}
