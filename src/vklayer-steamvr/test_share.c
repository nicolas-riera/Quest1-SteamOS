// test_share: SteamVR's shared semaphores between two processes, each with its own build of the layer: vrcompositor's
// (quest1_compat.c, glibc) and an Android application's (quest1_android.c, also with Android's C library). No GPU, no loader and no
// Android: a small driver below, with the habits of Meta's (docs/adreno-vk-extensions.md), and the loaders' first steps.
// tests/test_android_layer.py builds and runs it; docs/lepton-prep.md says what that proves.
//
//   test_share LAYER.so|-|gpu SOCKET compositor|app [rounds]     (-: the layer is linked into the program)
//
// Each side makes one timeline semaphore and gives it to the other as a file descriptor over a Unix socket. Round n: the application
// waits on the GPU for the compositor's n-1, draws n, signals n; the compositor waits for that on the GPU, checks that it reads n,
// signals its n. The picture is a number in a page they share.
//
// "gpu": the real thing instead, the system's Vulkan loader with the layer in it and the real driver (test_share_gpu.h). The picture is then an
// image that the compositor makes and the application imports, as SteamVR's are. On the headset that is one process on SteamOS and
// one in Lepton, before any OpenXR: test_share_apk.sh makes the application.
#define _GNU_SOURCE
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifdef IN_AN_APP // NativeActivity: nobody reads its stderr
#include <android/log.h>
#include <android/native_activity.h>
#define SAY(...) __android_log_print(ANDROID_LOG_INFO, "q1share", __VA_ARGS__)
#else
#define SAY(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#endif

static const char *who = "?";
#define FAIL(...)                                                                                                      \
	do {                                                                                                           \
		SAY("%s: FAILED at line %d:", who, __LINE__);                                                          \
		SAY(__VA_ARGS__);                                                                                      \
		_exit(1);                                                                                              \
	} while (0)
#define CHECK(x)                                                                                                       \
	do {                                                                                                           \
		if (!(x))                                                                                              \
			FAIL("%s (errno %d)", #x, errno);                                                              \
	} while (0)
#define OK(x)                                                                                                          \
	do {                                                                                                           \
		VkResult r_ = (x);                                                                                     \
		if (r_ != VK_SUCCESS)                                                                                  \
			FAIL("%s = %d", #x, r_);                                                                       \
	} while (0)

static uint64_t ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec;
}

// --- the driver ----------------------------------------------------------------------------------------
// One queue, run by one thread. Binary semaphores and SYNC_FD only; a wait of a fence it has not seen, or a very long one, says
// VK_TIMEOUT at once.

struct obj // what an application holds: a pointer to the loader's data first, one for an instance and its GPUs, one for a device and its queues
{
	void *data;
};
static int inst_data, dev_data;
static struct obj drv_inst = {&inst_data}, drv_pd = {&inst_data}, drv_dev = {&dev_data}, drv_queue = {&dev_data};

struct sem
{
	bool pending; // a submission signals it and nothing has waited for it yet
};
struct fence
{
	int state; // 0 not submitted, 1 submitted, 2 signaled
};
struct cmd // a command buffer: writes a number into the page, or checks the one there
{
	void *data;
	_Atomic uint32_t *page;
	uint32_t value;
	bool check;
};
struct work
{
	struct work *next;
	struct cmd *cmds[4];
	uint32_t ncmds;
	struct fence *fence;
};
static pthread_mutex_t gm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gc = PTHREAD_COND_INITIALIZER;
static struct work *ghead, **gtail = &ghead;
static unsigned gbusy, presents;
static char enabled[512]; // vkCreateDevice's extensions

static void *gpu(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&gm);
	for (;;) {
		while (!ghead)
			pthread_cond_wait(&gc, &gm);
		struct work *w = ghead;
		ghead = w->next;
		if (!ghead)
			gtail = &ghead;
		pthread_mutex_unlock(&gm);
		if (w->ncmds)
			usleep(200);
		for (uint32_t i = 0; i < w->ncmds; i++) {
			struct cmd *c = w->cmds[i];
			if (!c->check)
				atomic_store(c->page, c->value);
			else if (atomic_load(c->page) != c->value)
				FAIL("the picture is %u, waited for %u", atomic_load(c->page), c->value);
		}
		pthread_mutex_lock(&gm);
		if (w->fence)
			w->fence->state = 2;
		gbusy--;
		free(w);
		pthread_cond_broadcast(&gc);
	}
	return NULL;
}

static VkResult VKAPI_CALL drv_QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f)
{
	CHECK((struct obj *)q == &drv_queue);
	pthread_mutex_lock(&gm);
	for (uint32_t i = 0; i < n || (i == 0 && f); i++) {
		struct work *w = calloc(1, sizeof(*w));
		if (i < n) {
			if (s[i].pNext)
				FAIL("the driver got a structure it does not know: %d", ((const VkBaseInStructure *)s[i].pNext)->sType);
			for (uint32_t k = 0; k < s[i].waitSemaphoreCount; k++) {
				struct sem *x = (struct sem *)(uintptr_t)s[i].pWaitSemaphores[k];
				CHECK(x->pending);
				x->pending = false;
			}
			for (uint32_t k = 0; k < s[i].signalSemaphoreCount; k++) {
				struct sem *x = (struct sem *)(uintptr_t)s[i].pSignalSemaphores[k];
				CHECK(!x->pending);
				x->pending = true;
			}
			CHECK(s[i].commandBufferCount <= 4);
			for (uint32_t k = 0; k < s[i].commandBufferCount; k++)
				w->cmds[w->ncmds++] = (struct cmd *)s[i].pCommandBuffers[k];
		}
		if (f && i + 1 >= n) {
			w->fence = (struct fence *)(uintptr_t)f;
			CHECK(w->fence->state == 0);
			w->fence->state = 1;
		}
		*gtail = w;
		gtail = &w->next;
		gbusy++;
	}
	pthread_cond_broadcast(&gc);
	pthread_mutex_unlock(&gm);
	return VK_SUCCESS;
}

static VkResult VKAPI_CALL drv_QueueWaitIdle(VkQueue q)
{
	(void)q;
	pthread_mutex_lock(&gm);
	while (gbusy)
		pthread_cond_wait(&gc, &gm);
	pthread_mutex_unlock(&gm);
	return VK_SUCCESS;
}
static VkResult VKAPI_CALL drv_DeviceWaitIdle(VkDevice d) { (void)d; return drv_QueueWaitIdle(NULL); }

static VkResult VKAPI_CALL drv_CreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *ci, const VkAllocationCallbacks *a, VkSemaphore *out)
{
	(void)d, (void)a;
	for (const VkBaseInStructure *s = ci->pNext; s; s = s->pNext) {
		if (s->sType == VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO)
			return VK_ERROR_INITIALIZATION_FAILED;
		if (s->sType == VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO &&
		    (((const VkExportSemaphoreCreateInfo *)s)->handleTypes & ~VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT))
			return VK_ERROR_INVALID_EXTERNAL_HANDLE;
	}
	*out = (VkSemaphore)(uintptr_t)calloc(1, sizeof(struct sem));
	return VK_SUCCESS;
}
static void VKAPI_CALL drv_DestroySemaphore(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) { (void)d, (void)a; free((void *)(uintptr_t)s); }
static VkResult VKAPI_CALL drv_GetSemaphoreFdKHR(VkDevice d, const VkSemaphoreGetFdInfoKHR *i, int *fd)
{
	(void)d;
	if (i->handleType != VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT)
		return VK_ERROR_INVALID_EXTERNAL_HANDLE;
	pthread_mutex_lock(&gm);
	CHECK(((struct sem *)(uintptr_t)i->semaphore)->pending);
	pthread_mutex_unlock(&gm);
	*fd = -1; // "signaled already"
	return VK_SUCCESS;
}
static VkResult VKAPI_CALL drv_ImportSemaphoreFdKHR(VkDevice d, const VkImportSemaphoreFdInfoKHR *i) { (void)d, (void)i; return VK_ERROR_INVALID_EXTERNAL_HANDLE; }

static VkResult VKAPI_CALL drv_CreateFence(VkDevice d, const VkFenceCreateInfo *ci, const VkAllocationCallbacks *a, VkFence *out)
{
	(void)d, (void)ci, (void)a;
	*out = (VkFence)(uintptr_t)calloc(1, sizeof(struct fence));
	return VK_SUCCESS;
}
static void VKAPI_CALL drv_DestroyFence(VkDevice d, VkFence f, const VkAllocationCallbacks *a) { (void)d, (void)a; free((void *)(uintptr_t)f); }
static VkResult VKAPI_CALL drv_GetFenceStatus(VkDevice d, VkFence f)
{
	(void)d;
	pthread_mutex_lock(&gm);
	int st = ((struct fence *)(uintptr_t)f)->state;
	pthread_mutex_unlock(&gm);
	return st == 2 ? VK_SUCCESS : VK_NOT_READY;
}
static VkResult VKAPI_CALL drv_ResetFences(VkDevice d, uint32_t n, const VkFence *f)
{
	(void)d;
	pthread_mutex_lock(&gm);
	for (uint32_t i = 0; i < n; i++)
		((struct fence *)(uintptr_t)f[i])->state = 0;
	pthread_mutex_unlock(&gm);
	return VK_SUCCESS;
}
static VkResult VKAPI_CALL drv_WaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout)
{
	(void)d, (void)all;
	if (timeout > 1000000000ull)
		return VK_TIMEOUT;
	uint64_t end = ns() + timeout;
	for (;;) {
		bool done = true, seen = true;
		pthread_mutex_lock(&gm);
		for (uint32_t i = 0; i < n; i++) {
			int st = ((struct fence *)(uintptr_t)f[i])->state;
			done &= st == 2;
			seen &= st != 0;
		}
		pthread_mutex_unlock(&gm);
		if (done)
			return VK_SUCCESS;
		if (!seen || ns() >= end)
			return VK_TIMEOUT;
		usleep(50);
	}
}

static VkResult VKAPI_CALL drv_QueuePresentKHR(VkQueue q, const VkPresentInfoKHR *pi)
{
	(void)q;
	pthread_mutex_lock(&gm);
	for (uint32_t i = 0; i < pi->waitSemaphoreCount; i++) {
		struct sem *x = (struct sem *)(uintptr_t)pi->pWaitSemaphores[i];
		CHECK(x->pending); // else the driver has no such signal yet: a present that waits for ever, or tears
		x->pending = false;
	}
	presents++;
	pthread_mutex_unlock(&gm);
	return VK_SUCCESS;
}

static VkResult VKAPI_CALL drv_AllocateMemory(VkDevice d, const VkMemoryAllocateInfo *ai, const VkAllocationCallbacks *a, VkDeviceMemory *out)
{
	(void)d, (void)ai, (void)a;
	*out = (VkDeviceMemory)(uintptr_t)16;
	return VK_SUCCESS;
}

static const char *const drv_exts[] = {"VK_KHR_external_memory_fd", "VK_KHR_external_semaphore_fd", "VK_KHR_image_format_list", "VK_KHR_swapchain",
                                       "VK_ANDROID_external_memory_android_hardware_buffer", "VK_EXT_queue_family_foreign"};
#define NEXTS (sizeof(drv_exts) / sizeof(drv_exts[0]))
static VkResult VKAPI_CALL drv_EnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *l, uint32_t *n, VkExtensionProperties *p)
{
	(void)pd, (void)l;
	uint32_t c = p && *n < NEXTS ? *n : NEXTS;
	for (uint32_t i = 0; p && i < c; i++) {
		memset(&p[i], 0, sizeof(p[i]));
		snprintf(p[i].extensionName, sizeof(p[i].extensionName), "%s", drv_exts[i]);
		p[i].specVersion = 1;
	}
	*n = c;
	return VK_SUCCESS;
}
static void VKAPI_CALL drv_GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f) { (void)pd; CHECK(!f->pNext); }
static void VKAPI_CALL drv_GetPhysicalDeviceProperties(VkPhysicalDevice pd, VkPhysicalDeviceProperties *p)
{
	(void)pd;
	memset(p, 0, sizeof(*p));
	p->apiVersion = VK_API_VERSION_1_1;
}
static void VKAPI_CALL drv_GetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p) { CHECK(!p->pNext); drv_GetPhysicalDeviceProperties(pd, &p->properties); }
static void VKAPI_CALL drv_GetPhysicalDeviceMemoryProperties(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties *p) { (void)pd; memset(p, 0, sizeof(*p)); }
static void VKAPI_CALL drv_GetPhysicalDeviceExternalSemaphoreProperties(VkPhysicalDevice pd, const VkPhysicalDeviceExternalSemaphoreInfo *i, VkExternalSemaphoreProperties *p)
{
	(void)pd;
	bool ok = !i->pNext && i->handleType == VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
	p->externalSemaphoreFeatures = ok ? VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT : 0;
	p->compatibleHandleTypes = p->exportFromImportedHandleTypes = ok ? i->handleType : 0;
}
static VkResult VKAPI_CALL drv_CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a, VkInstance *out)
{
	(void)a;
	for (uint32_t i = 0; i < ci->enabledExtensionCount; i++)
		if (!strcmp(ci->ppEnabledExtensionNames[i], VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
			return VK_ERROR_EXTENSION_NOT_PRESENT; // listed before the first instance, refused after
	*out = (VkInstance)&drv_inst;
	return VK_SUCCESS;
}
static void VKAPI_CALL drv_DestroyInstance(VkInstance i, const VkAllocationCallbacks *a) { (void)i, (void)a; }
static VkResult VKAPI_CALL drv_CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *a, VkDevice *out)
{
	(void)pd, (void)a;
	CHECK(!ci->pNext);
	for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
		bool have = false;
		for (uint32_t k = 0; k < NEXTS; k++)
			have |= !strcmp(drv_exts[k], ci->ppEnabledExtensionNames[i]);
		if (!have)
			return VK_ERROR_EXTENSION_NOT_PRESENT;
		strcat(strcat(enabled, ci->ppEnabledExtensionNames[i]), " ");
	}
	*out = (VkDevice)&drv_dev;
	pthread_t t;
	CHECK(pthread_create(&t, NULL, gpu, NULL) == 0);
	return VK_SUCCESS;
}
static void VKAPI_CALL drv_DestroyDevice(VkDevice d, const VkAllocationCallbacks *a) { (void)d, (void)a; }
static void VKAPI_CALL drv_nothing(void) {}

static PFN_vkVoidFunction VKAPI_CALL drv_gdpa(VkDevice d, const char *name)
{
	(void)d;
#define F(f)                                                                                                           \
	if (!strcmp(name, "vk" #f))                                                                                    \
		return (PFN_vkVoidFunction)drv_##f;
	F(DestroyDevice) F(QueueSubmit) F(QueueWaitIdle) F(DeviceWaitIdle) F(CreateSemaphore) F(DestroySemaphore) F(GetSemaphoreFdKHR)
	F(ImportSemaphoreFdKHR) F(CreateFence) F(DestroyFence) F(GetFenceStatus) F(ResetFences) F(WaitForFences) F(QueuePresentKHR)
	F(AllocateMemory)
	return NULL;
}
static PFN_vkVoidFunction VKAPI_CALL drv_gipa(VkInstance i, const char *name)
{
	(void)i;
	F(CreateInstance) F(DestroyInstance) F(CreateDevice) F(EnumerateDeviceExtensionProperties) F(GetPhysicalDeviceFeatures2)
	F(GetPhysicalDeviceProperties) F(GetPhysicalDeviceProperties2) F(GetPhysicalDeviceMemoryProperties)
	F(GetPhysicalDeviceExternalSemaphoreProperties)
#undef F
	PFN_vkVoidFunction f = drv_gdpa(NULL, name);
	return f ? f : (PFN_vkVoidFunction)drv_nothing;
}

// --- the loader --------------------------------------------------------------------------------------------

static bool android_layer; // the application's build, loaded as Android's loader does
static PFN_vkGetInstanceProcAddr gipa;
static PFN_vkGetDeviceProcAddr gdpa;

#ifdef STATIC_LAYER // Android's C library without its dynamic linker: the layer is part of the program
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t *, VkLayerProperties *);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceLayerProperties(VkPhysicalDevice, uint32_t *, VkLayerProperties *);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *, uint32_t *, VkExtensionProperties *);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char *, uint32_t *, VkExtensionProperties *);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *);
int __android_log_print(int prio, const char *tag, const char *fmt, ...);
int __android_log_print(int prio, const char *tag, const char *fmt, ...)
{
	va_list ap;
	(void)prio;
	va_start(ap, fmt);
	fprintf(stderr, "[%s] ", tag);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	return 0;
}
static void *sym(void *lib, const char *name)
{
	(void)lib;
#define S(f)                                                                                                           \
	if (!strcmp(name, #f))                                                                                         \
		return (void *)f;
	S(vkEnumerateInstanceLayerProperties) S(vkEnumerateDeviceLayerProperties) S(vkEnumerateInstanceExtensionProperties)
	S(vkEnumerateDeviceExtensionProperties) S(vkGetInstanceProcAddr) S(vkGetDeviceProcAddr)
#undef S
	return NULL;
}
#else
static void *sym(void *lib, const char *name) { return dlsym(lib, name); }
#endif

static void load_layer(const char *path)
{
	void *lib = NULL;
	if (strcmp(path, "-") != 0 && !(lib = dlopen(path, RTLD_NOW | RTLD_LOCAL)))
		FAIL("%s", dlerror());
	PFN_vkEnumerateInstanceLayerProperties il = (PFN_vkEnumerateInstanceLayerProperties)sym(lib, "vkEnumerateInstanceLayerProperties");
	if (!il) { // the desktop loader
		PFN_vkNegotiateLoaderLayerInterfaceVersion neg =
		    (PFN_vkNegotiateLoaderLayerInterfaceVersion)sym(lib, "vkNegotiateLoaderLayerInterfaceVersion");
		CHECK(neg);
		VkNegotiateLayerInterface v = {LAYER_NEGOTIATE_INTERFACE_STRUCT, NULL, 2, NULL, NULL, NULL};
		OK(neg(&v));
		gipa = v.pfnGetInstanceProcAddr;
		gdpa = v.pfnGetDeviceProcAddr;
		return;
	}
	// Android's (layers_extensions.cpp, LayerLibrary::EnumerateLayers): the functions it wants, and the device's list of layers with
	// the very same properties, without which vkCreateDevice goes past the layer
	android_layer = true;
	PFN_vkEnumerateInstanceExtensionProperties ie =
	    (PFN_vkEnumerateInstanceExtensionProperties)sym(lib, "vkEnumerateInstanceExtensionProperties");
	PFN_vkEnumerateDeviceLayerProperties dl = (PFN_vkEnumerateDeviceLayerProperties)sym(lib, "vkEnumerateDeviceLayerProperties");
	PFN_vkEnumerateDeviceExtensionProperties de =
	    (PFN_vkEnumerateDeviceExtensionProperties)sym(lib, "vkEnumerateDeviceExtensionProperties");
	CHECK(ie && dl && de);
	uint32_t n = 0;
	OK(il(&n, NULL));
	CHECK(n == 1);
	VkLayerProperties a, b;
	memset(&a, 0, sizeof(a)), memset(&b, 0, sizeof(b));
	OK(il(&n, &a));
	OK(dl(VK_NULL_HANDLE, &n, NULL));
	CHECK(n == 1);
	OK(dl(VK_NULL_HANDLE, &n, &b));
	CHECK(!memcmp(&a, &b, sizeof(a)) && !strcmp(a.layerName, "VK_LAYER_QUEST1_steamvr_compat"));
	VkExtensionProperties e;
	OK(ie(a.layerName, &n, NULL));
	CHECK(n == 1);
	OK(ie(a.layerName, &n, &e));
	CHECK(!strcmp(e.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)); // else the loader refuses it when the driver no longer lists it
	OK(de(VK_NULL_HANDLE, a.layerName, &n, NULL));
	CHECK(n == 1);
	OK(de(VK_NULL_HANDLE, a.layerName, &n, &e));
	CHECK(!strcmp(e.extensionName, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME));
	gipa = (PFN_vkGetInstanceProcAddr)sym(lib, "vkGetInstanceProcAddr");
	gdpa = (PFN_vkGetDeviceProcAddr)sym(lib, "vkGetDeviceProcAddr");
	CHECK(gipa && gdpa);
}

static int sock;
#include "test_share_gpu.h"

// --- the two programs ----------------------------------------------------------------------------------------

static void give_fd(int fd)
{
	char c = 'f', b[CMSG_SPACE(sizeof(int))] = {0};
	struct iovec io = {&c, 1};
	struct msghdr m = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = b, .msg_controllen = sizeof(b)};
	struct cmsghdr *h = CMSG_FIRSTHDR(&m);
	h->cmsg_level = SOL_SOCKET;
	h->cmsg_type = SCM_RIGHTS;
	h->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(h), &fd, sizeof(int));
	CHECK(sendmsg(sock, &m, 0) == 1);
	close(fd);
}
static int take_fd(void)
{
	char c, b[CMSG_SPACE(sizeof(int))] = {0};
	struct iovec io = {&c, 1};
	struct msghdr m = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = b, .msg_controllen = sizeof(b)};
	CHECK(recvmsg(sock, &m, 0) == 1 && CMSG_FIRSTHDR(&m));
	int fd;
	memcpy(&fd, CMSG_DATA(CMSG_FIRSTHDR(&m)), sizeof(int));
	return fd;
}

//! The counter itself, as the other build will read it: a page, the value at 0, the futex word at 8
static void check_layout(int fd, uint64_t value)
{
	struct stat st;
	CHECK(fstat(fd, &st) == 0 && st.st_size == 4096);
	const uint8_t *p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
	CHECK(p != MAP_FAILED);
	uint64_t v;
	memcpy(&v, p, 8);
	if (v != value)
		FAIL("the counter holds %llu, not %llu", (unsigned long long)v, (unsigned long long)value);
	munmap((void *)p, 4096);
}

int main(int argc, char **argv)
{
	CHECK(argc >= 4);
	who = argv[3];
	bool app = !strcmp(who, "app");
	uint32_t rounds = argc > 4 ? (uint32_t)atoi(argv[4]) : 200;
	alarm(600); // the other side may be an Android that still starts

	struct sockaddr_un sa = {.sun_family = AF_UNIX};
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", argv[2]);
	socklen_t len = sizeof(sa);
	if (sa.sun_path[0] == '@') { // an abstract one, as SteamVR's
		len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(argv[2]));
		sa.sun_path[0] = 0;
	}
	sock = socket(AF_UNIX, SOCK_STREAM, 0);
	if (app) {
		for (int i = 0; connect(sock, (struct sockaddr *)&sa, len) != 0; i++, usleep(50000))
			CHECK(i < 1200);
	} else {
		int l = sock;
		CHECK(bind(l, (struct sockaddr *)&sa, len) == 0 && listen(l, 1) == 0);
		CHECK((sock = accept(l, NULL, NULL)) >= 0);
	}

	alarm(60);
	const bool gpu_test = !strcmp(argv[1], "gpu");
	if (gpu_test)
		gipa = g_loader();
	else
		load_layer(argv[1]);
	VkLayerInstanceLink il = {NULL, drv_gipa, NULL};
	VkLayerInstanceCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, .function = VK_LAYER_LINK_INFO};
	ic.u.pLayerInfo = &il;
	VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "test_share", 1, NULL, 0, VK_API_VERSION_1_1};
	VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, gpu_test ? NULL : &ic, 0, &ai, 0, NULL, 0, NULL};
	VkInstance inst;
	PFN_vkCreateInstance CreateInstance = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
	// As with OpenXR: the application looks at the list, SteamVR's client makes an instance of its own, then the application's
	const char *utils = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
	bool listed = !gpu_test;
	if (gpu_test) {
		static VkExtensionProperties all[64];
		uint32_t k = 64;
		OK(((PFN_vkEnumerateInstanceExtensionProperties)gipa(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"))(NULL, &k, all));
		for (uint32_t i = 0; i < k; i++)
			listed |= !strcmp(all[i].extensionName, utils);
		OK(CreateInstance(&ici, NULL, &inst));
		((PFN_vkDestroyInstance)gipa(inst, "vkDestroyInstance"))(inst, NULL);
	}
	if (listed) {
		ici.enabledExtensionCount = 1;
		ici.ppEnabledExtensionNames = &utils;
	}
	OK(CreateInstance(&ici, NULL, &inst));
	if (listed) {
		PFN_vkCreateDebugUtilsMessengerEXT make = (PFN_vkCreateDebugUtilsMessengerEXT)gipa(inst, "vkCreateDebugUtilsMessengerEXT");
		VkDebugUtilsMessengerCreateInfoEXT mc = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
		VkDebugUtilsMessengerEXT m;
		CHECK(make);
		OK(make(inst, &mc, NULL, &m));
	}
	VkPhysicalDevice pd = (VkPhysicalDevice)&drv_pd;
	if (gpu_test) {
		pd = g_pick(inst);
		gdpa = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
	}

#define I(f) PFN_vk##f f = (PFN_vk##f)gipa(inst, "vk" #f)
	I(EnumerateDeviceExtensionProperties);
	I(GetPhysicalDeviceFeatures2);
	I(GetPhysicalDeviceExternalSemaphoreProperties);
	I(CreateDevice);
	I(DestroyInstance);
	uint32_t n = 0, timelines = 0;
	VkExtensionProperties ep[256];
	OK(EnumerateDeviceExtensionProperties(pd, NULL, &n, NULL));
	CHECK(n > 0 && n <= 256);
	OK(EnumerateDeviceExtensionProperties(pd, NULL, &n, ep));
	for (uint32_t i = 0; i < n; i++)
		timelines += !strcmp(ep[i].extensionName, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
	if (timelines != 1)
		FAIL("VK_KHR_timeline_semaphore is listed %u times: is the layer in?", timelines);
	if (android_layer)
		CHECK(n == NEXTS + 1); // nothing else that an application might then use
	VkPhysicalDeviceTimelineSemaphoreFeatures tf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
	VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &tf};
	GetPhysicalDeviceFeatures2(pd, &f2);
	CHECK(tf.timelineSemaphore && f2.pNext == &tf);
	VkSemaphoreTypeCreateInfo tt = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, NULL, VK_SEMAPHORE_TYPE_TIMELINE, 100};
	VkPhysicalDeviceExternalSemaphoreInfo xi = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO, &tt,
	                                            VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
	VkExternalSemaphoreProperties xp = {VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
	GetPhysicalDeviceExternalSemaphoreProperties(pd, &xi, &xp);
	CHECK(xp.externalSemaphoreFeatures ==
	      (VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT));

	const char *exts[] = {"VK_KHR_external_memory_fd", "VK_KHR_timeline_semaphore", "VK_KHR_external_semaphore_fd", "VK_KHR_image_format_list"};
	uint32_t nexts = 4;
	if (gpu_test) { // what the driver has of them: a virtual machine's or lavapipe lacks some, the layer's semaphores go through all the same
		nexts = 0;
		for (uint32_t k = 0; k < 4; k++)
			for (uint32_t i = 0; i < n; i++)
				if (!strcmp(ep[i].extensionName, exts[k])) {
					exts[nexts++] = exts[k];
					break;
				}
		SAY("%s: %u of the 4 extensions SteamVR's client wants shared things from", who, nexts);
	}
	VkLayerDeviceLink dl = {NULL, drv_gipa, drv_gdpa};
	VkLayerDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, .pNext = &tf, .function = VK_LAYER_LINK_INFO};
	dc.u.pLayerInfo = &dl;
	float prio = 1;
	VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio};
	if (gpu_test)
		qi.queueFamilyIndex = g_family;
	VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, gpu_test ? (const void *)&tf : &dc};
	di.queueCreateInfoCount = 1;
	di.pQueueCreateInfos = &qi;
	di.enabledExtensionCount = nexts;
	di.ppEnabledExtensionNames = exts;
	VkDevice dev;
	OK(CreateDevice(pd, &di, NULL, &dev));
	CHECK(gpu_test || !strstr(enabled, "timeline"));
	if (android_layer) // what it asked for and nothing more
		CHECK(!strcmp(enabled, "VK_KHR_external_memory_fd VK_KHR_external_semaphore_fd VK_KHR_image_format_list "));

#define D(f) PFN_vk##f f = (PFN_vk##f)gdpa(dev, "vk" #f)
	D(CreateSemaphore);
	D(DestroySemaphore);
	D(GetSemaphoreFdKHR);
	D(ImportSemaphoreFdKHR);
	D(WaitSemaphoresKHR);
	D(SignalSemaphoreKHR);
	D(GetSemaphoreCounterValueKHR);
	D(QueueSubmit);
	D(QueueWaitIdle);
	D(CreateFence);
	D(DestroyFence);
	D(WaitForFences);
	D(ResetFences);
	D(DestroyDevice);
	VkQueue queue = (VkQueue)&drv_queue;
	if (gpu_test)
		queue = g_open(inst, pd, dev, app);
	else
		g_agree(false);

	// the picture's page
	int page_fd = app ? take_fd() : (int)syscall(__NR_memfd_create, "picture", 0u);
	CHECK(page_fd >= 0 && (app || ftruncate(page_fd, 4096) == 0));
	_Atomic uint32_t *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, page_fd, 0);
	CHECK(page != MAP_FAILED);
	if (!app)
		give_fd(page_fd);

	// mine starts at 100 and goes out; the other's comes in, over a semaphore made as vrclient makes it
	VkExportSemaphoreCreateInfo xe = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, &tt, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
	VkSemaphoreCreateInfo sc = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &xe};
	VkSemaphore mine, theirs;
	OK(CreateSemaphore(dev, &sc, NULL, &mine));
	VkSemaphoreGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, NULL, mine, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
	int fd;
	OK(GetSemaphoreFdKHR(dev, &gi, &fd));
	give_fd(fd);
	VkSemaphoreTypeCreateInfo t0 = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, NULL, VK_SEMAPHORE_TYPE_TIMELINE, 0};
	sc.pNext = &t0;
	OK(CreateSemaphore(dev, &sc, NULL, &theirs));
	VkImportSemaphoreFdInfoKHR ii = {VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, NULL, theirs, 0,
	                                 VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT, take_fd()};
	OK(ImportSemaphoreFdKHR(dev, &ii));
	uint64_t v = 0;
	OK(GetSemaphoreCounterValueKHR(dev, theirs, &v));
	CHECK(v >= 100);

	// a wait that ends without the value
	uint64_t far = 1000000, t = ns();
	VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, NULL, 0, 1, &theirs, &far};
	CHECK(WaitSemaphoresKHR(dev, &wi, 30000000) == VK_TIMEOUT);
	CHECK(ns() - t >= 30000000);

	VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VkFence fence;
	OK(CreateFence(dev, &fc, NULL, &fence));
	VkSemaphoreCreateInfo bc = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
	VkSemaphore shown;
	OK(CreateSemaphore(dev, &bc, NULL, &shown));
	PFN_vkQueuePresentKHR QueuePresentKHR = android_layer ? (PFN_vkQueuePresentKHR)gdpa(dev, "vkQueuePresentKHR") : NULL;

	// "gpu" without a shared image: the number is written by the CPU, between a submission that waited and one that signals
	const bool by_hand = gpu_test && !g_picture;
	VkSemaphore between = VK_NULL_HANDLE;
	if (by_hand) {
		t0.initialValue = 100;
		OK(CreateSemaphore(dev, &sc, NULL, &between));
	}

	t = ns();
	uint64_t worst = 0;
	for (uint32_t i = 1; i <= rounds; i++) {
		uint64_t r0 = ns(), wait = app ? 100 + i - 1 : 100 + i, signal[2] = {100 + i, 0};
		struct cmd c = {&dev_data, page, i, !app};
		VkCommandBuffer cb = gpu_test ? g_record(i) : (VkCommandBuffer)&c;
		VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		VkSemaphore sig[2] = {mine, shown};
		VkTimelineSemaphoreSubmitInfo ti = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, NULL, 1, &wait, 2, signal};
		VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &ti, 1, &theirs, &stage, 1, &cb, QueuePresentKHR ? 2 : 1, sig};
		if (by_hand && app) {
			VkSubmitInfo first = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &ti, 1, &theirs, &stage, 0, NULL, 1, &between};
			OK(QueueSubmit(queue, 1, &first, VK_NULL_HANDLE));
			VkSemaphoreWaitInfo wb = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, NULL, 0, 1, &between, signal};
			OK(WaitSemaphoresKHR(dev, &wb, UINT64_MAX));
			atomic_store(page, i);
		}
		OK(QueueSubmit(queue, 1, &si, fence));
		if (QueuePresentKHR) { // an application's own window, with the submission still waiting for the compositor
			VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 1, &shown};
			OK(QueuePresentKHR(queue, &pi));
		}
		if (i % 2) {
			OK(WaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));
		} else {
			VkSemaphoreWaitInfo wm = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, NULL, 0, 1, &mine, signal};
			OK(WaitSemaphoresKHR(dev, &wm, UINT64_MAX));
			OK(QueueWaitIdle(queue));
		}
		OK(ResetFences(dev, 1, &fence));
		if (gpu_test)
			g_check(i);
		if (by_hand && !app)
			CHECK(atomic_load(page) >= i); // (it may be drawing the next already)
		uint64_t took = ns() - r0;
		if (took > worst)
			worst = took;
	}
	double each = (ns() - t) / 1e6 / rounds;
	CHECK(!QueuePresentKHR || presents == rounds);

	// the CPU's signal, and the last word from the other side
	VkSemaphoreSignalInfo ss = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, NULL, mine, 5000};
	OK(SignalSemaphoreKHR(dev, &ss));
	uint64_t last = 5000;
	wi.pValues = &last;
	OK(WaitSemaphoresKHR(dev, &wi, 20000000000ull));
	gi.semaphore = theirs; // an imported one can be given on: vrclient does so
	OK(GetSemaphoreFdKHR(dev, &gi, &fd));
	check_layout(fd, 5000);
	close(fd);

	if (android_layer) { // a sync file of a submission that is still waiting for a value
		uint64_t none = 0;
		VkTimelineSemaphoreSubmitInfo ti = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, NULL, 1, &last, 1, &none};
		VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &ti, 1, &theirs, &stage, 0, NULL, 1, &shown};
		OK(QueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
		VkSemaphoreGetFdInfoKHR sy = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, NULL, shown, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
		OK(GetSemaphoreFdKHR(dev, &sy, &fd));
	}
	OK(QueueWaitIdle(queue));

	if (between)
		DestroySemaphore(dev, between, NULL);
	DestroySemaphore(dev, shown, NULL);
	DestroySemaphore(dev, mine, NULL);
	DestroySemaphore(dev, theirs, NULL);
	DestroyFence(dev, fence, NULL);
	if (gpu_test)
		g_close();
	DestroyDevice(dev, NULL);
	DestroyInstance(inst, NULL);
	// A signal that did not wake the other process costs the layer's own look, every 10 ms
	SAY("%s: %u rounds%s, %.2f ms each, %.2f at worst", who, rounds, gpu_test ? g_said() : "", each, worst / 1e6);
	char c = 'x';
	CHECK(write(sock, &c, 1) == 1 && read(sock, &c, 1) == 1);
	SAY("%s: %s", who, each < 8 ? "OK" : "SLOW");
	return each < 8 ? 0 : 3;
}

#ifdef IN_AN_APP
static void *run(void *arg)
{
	(void)arg;
	char *av[] = {"test_share", "gpu", "@q1share", "app", "300"};
	main(5, av);
	return NULL;
}
__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity *a, void *state, size_t n)
{
	(void)a, (void)state, (void)n;
	pthread_t t;
	pthread_create(&t, NULL, run, NULL);
}
#endif
