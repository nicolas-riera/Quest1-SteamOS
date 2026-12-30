// quest1_android.c: the layer for an Android application in Lepton (issue #94, docs/lepton-prep.md), built by build_android.sh.
//
// SteamVR's client in the application (vrclient.so, its OpenXR runtime) shares timeline semaphores with vrcompositor as file
// descriptors, and Meta's driver has neither. vrcompositor, outside the container, has them from this layer (quest1_compat.c):
// what crosses over is a counter in a memfd (quest1_compat_timeline.c). So this is the same code, file by file, for the other
// side: the semaphores, the submissions that wait for them and signal them, the fences, the instance and the device. Everything
// that is vrcompositor's, Steam's or Monado's is left out: the stubs below say what.
//
// Android's loader knows no manifest. It asks the library for its layers through functions of their Vulkan names (the end of this
// file), and leaves a layer out of the device's calls unless the device's list has it too, with the same properties.
//
// tests/test_android_layer.py runs it against vrcompositor's side, in another process and with another C library.
#define _GNU_SOURCE
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
struct AHardwareBuffer;
#include <vulkan/vulkan_android.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>

#include "quest1_appring.h"
#include "quest1_app_done.h"
#include "quest1_bionic.h"
#include "quest1_registry.h"

#define LAYER_NAME "VK_LAYER_QUEST1_steamvr_compat" // the name in Lepton's gpu_debug_layers (liblepton-q1.sh)
#define EXPORT __attribute__((visibility("default")))

#ifdef __ANDROID__
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "quest1_compat", __VA_ARGS__)
#else
#define LOG(...) fprintf(stderr, "[quest1_compat] " __VA_ARGS__)
#endif

#define Q1_APP_LAYER 1
#include "quest1_compat_core.h"

static void init_fake(void)
{
	snprintf(fake_names[0], VK_MAX_EXTENSION_NAME_SIZE, "%s", VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
	fake_spec[0] = VK_KHR_TIMELINE_SEMAPHORE_SPEC_VERSION;
	fake_count = 1;
}

// --- what an application has none of ----------------------------------------------------------------

struct submit_job;
static bool fx_enabled(void) { return false; }                                                // quest1_facet.c
static PFN_vkVoidFunction fx_iproc(const char *name) { return NULL; }
static void fx_destroy(struct device *d) {}
static PFN_vkVoidFunction qd_proc(const char *name) { return NULL; }                          // quest1_display.c
static void ft(const char *what, int64_t arg);
static bool qd_event_wait_pending(struct device *d, VkFence f, uint64_t timeout, VkResult *r) { return false; }
static void qd_events_device_gone(struct device *d) {}
static void su_submit(uint32_t n, const VkSubmitInfo *submits);                               // quest1_sameupdate.c
static void qsp_submit(uint32_t n, const VkSubmitInfo *submits);                              // quest1_rpmerge.c
static VkCommandBuffer qmc_submit(uint32_t n, const VkSubmitInfo *submits, uint32_t *at);       // quest1_compose.c
static bool qdb_vrlink(void);                                                                // quest1_modifier.c
static void qrw_submitted(VkQueue queue, uint32_t n, const VkSubmitInfo *submits) {}          // quest1_ringwrap.c
static void qr_forget(VkDevice device, VkQueryPool pool) {}                                   // quest1_compat_queryresults.c
static void pc_open(struct device *d, PFN_vkGetDeviceProcAddr gdpa) {}                        // quest1_compat_pcache.c
static void pc_close(struct device *d) {}
static void ub_drop(struct device *d, VkCommandPool pool, VkCommandBuffer cb) {}             // quest1_compat_cmdbuf.c
static void qcr_begin(void) {}                                                                // quest1_ctxring.c
static bool qcr_end(void) { return false; }
static void ql_device_gone(const struct device *d) {}                                          // quest1_live.c
static void qkd_device_gone(const struct device *d) {}                                         // quest1_ctrls_draw.c
static void qnv_prewarm(void) {}                                                              // quest1_modifier.c

// The rest of the layer, in quest1_compat.c's order:
#include "quest1_compat_timeline.c"
#include "quest1_apporder.c"
#include "quest1_compat_submit.c"
#include "quest1_compat_physdev.c"
#include "quest1_compat_sync.c"
#include "quest1_compat_ring.c"
#include "quest1_gpu_ring.h"
#include "quest1_names.h"
#include "quest1_compat_device.c"

static void ft(const char *what, int64_t arg) {}
static void su_submit(uint32_t n, const VkSubmitInfo *submits) {}
static uint32_t qwc_submit(VkQueue queue, struct submit_job **last, uint32_t n, const VkSubmitInfo *submits) { return 0; }
static void qwc_device_gone(struct device *d) {}
static void qsp_submit(uint32_t n, const VkSubmitInfo *submits) {}
static VkCommandBuffer qmc_submit(uint32_t n, const VkSubmitInfo *submits, uint32_t *at) { return VK_NULL_HANDLE; }
static bool qdb_vrlink(void) { return false; }

// --- an application's own ----------------------------------------------------------------------------

//! vrclient's 256 MB transfer ring, which it makes in every application and hardly uses there: backed as it is touched
static VKAPI_ATTR VkResult VKAPI_CALL app_AllocateMemory(VkDevice device, const VkMemoryAllocateInfo *ai,
                                                         const VkAllocationCallbacks *alloc, VkDeviceMemory *out)
{
	if (ai->allocationSize >= LAZY_MIN_SIZE && called_from_vrclient())
		lazy_hint(ai->allocationSize);
	VkResult r = device_of(device)->AllocateMemory(device, ai, alloc, out);
	if (r != VK_SUCCESS)
		LOG("vkAllocateMemory of %llu bytes, type %u%s: %d\n", (unsigned long long)ai->allocationSize, ai->memoryTypeIndex,
		    find_struct(ai->pNext, VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR) ? ", shared by SteamVR" : "", r);
	return r;
}

// Where an application's time goes, in one line every 5 s: how often it submits and its longest pause, how long its own threads wait for
// semaphores, fences and the queue, how long the GPU takes (what the completion thread waits for each submission)
enum { T_SEMAPHORE, T_FENCE, T_IDLE, T_GPU, T_KINDS };
static struct
{
	_Atomic uint64_t n, ns, longest;
} spent[T_KINDS];
static _Atomic uint64_t submits, last_submit, longest_pause, told;

static void raise_to(_Atomic uint64_t *most, uint64_t v)
{
	uint64_t was = atomic_load(most);
	while (was < v && !atomic_compare_exchange_weak(most, &was, v))
		;
}
static void spend(int kind, uint64_t since)
{
	uint64_t ns = now_ns() - since;
	atomic_fetch_add(&spent[kind].n, 1);
	atomic_fetch_add(&spent[kind].ns, ns);
	raise_to(&spent[kind].longest, ns);
}
static void tell(uint64_t now)
{
	uint64_t since = atomic_load(&told);
	if (!since) {
		atomic_compare_exchange_strong(&told, &since, now);
		return;
	}
	if (now - since < 5000000000ull || !atomic_compare_exchange_strong(&told, &since, now))
		return;
	char all[400] = "";
	size_t len = 0;
	static const char *const names[T_KINDS] = {"semaphores", "fences", "queue idle", "the GPU"};
	for (int k = 0; k < T_KINDS; k++) {
		uint64_t n = atomic_exchange(&spent[k].n, 0), ns = atomic_exchange(&spent[k].ns, 0), most = atomic_exchange(&spent[k].longest, 0);
		len += (size_t)snprintf(all + len, sizeof(all) - len, "; %s %llu x %.1f ms (longest %.0f)", names[k], (unsigned long long)n,
		                        n ? ns / 1e6 / (double)n : 0.0, most / 1e6);
	}
	LOG("%llu submissions in %.1f s, longest pause %.0f ms; waited for%s\n", (unsigned long long)atomic_exchange(&submits, 0),
	    (now - since) / 1e9, atomic_exchange(&longest_pause, 0) / 1e6, all + 1);
}

static VKAPI_ATTR VkResult VKAPI_CALL app_QueueSubmit(VkQueue queue, uint32_t n, const VkSubmitInfo *submits_, VkFence fence)
{
	uint64_t now = now_ns(), last = atomic_exchange(&last_submit, now);
	atomic_fetch_add(&submits, 1);
	if (last)
		raise_to(&longest_pause, now - last);
	tell(now);
	return QueueSubmit(queue, n, submits_, fence);
}
static VKAPI_ATTR VkResult VKAPI_CALL app_WaitSemaphores(VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout)
{
	uint64_t t = now_ns();
	VkResult r = WaitSemaphores(device, info, timeout);
	spend(T_SEMAPHORE, t);
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL app_QueueWaitIdle(VkQueue queue)
{
	uint64_t t = now_ns();
	VkResult r = QueueWaitIdle(queue);
	spend(T_IDLE, t);
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL app_DeviceWaitIdle(VkDevice device)
{
	uint64_t t = now_ns();
	VkResult r = DeviceWaitIdle(device);
	spend(T_IDLE, t);
	return r;
}
// (the fences are timed here, under WaitForFences: that one looks at who calls it, quest1_compat_sync.c)
static PFN_vkWaitForFences driver_wait;
static VKAPI_ATTR VkResult VKAPI_CALL timed_driver_wait(VkDevice device, uint32_t n, const VkFence *fences, VkBool32 all, uint64_t timeout)
{
	char name[16] = "";
	pthread_getname_np(pthread_self(), name, sizeof(name));
	uint64_t t = now_ns();
	VkResult r = driver_wait(device, n, fences, all, timeout);
	bool ours = !strcmp(name, "q1compat done");
	if (!ours || r != VK_TIMEOUT)
		spend(ours ? T_GPU : T_FENCE, t);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc, VkInstance *out);

// What an application asks for, and what became of it: the first thing to read when one does not start
static void say_names(const char *what, uint32_t n, const char *const *names)
{
	char all[1024] = "";
	size_t len = 0;
	for (uint32_t i = 0; i < n && len < sizeof(all); i++)
		len += (size_t)snprintf(all + len, sizeof(all) - len, " %s", names[i]);
	LOG("%s:%s\n", what, all);
}

static VKAPI_ATTR VkResult VKAPI_CALL app_CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc, VkInstance *out)
{
	say_names("vkCreateInstance with", ci->enabledExtensionCount, ci->ppEnabledExtensionNames);
	return CreateInstance(ci, alloc, out);
}

static VKAPI_ATTR VkResult VKAPI_CALL app_CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *alloc,
                                                       VkDevice *out)
{
	say_names("vkCreateDevice with", ci->enabledExtensionCount, ci->ppEnabledExtensionNames);
	VkResult r = CreateDevice(pd, ci, alloc, out);
	if (r != VK_SUCCESS)
		LOG("vkCreateDevice: %d\n", r);
	struct device *d = r == VK_SUCCESS ? device_of(*out) : NULL;
	if (d && d->WaitForFences) {
		driver_wait = d->WaitForFences;
		d->WaitForFences = timed_driver_wait;
	}
	return r;
}

// vkQueueSubmit returns before the driver has the work (quest1_compat_submit.c). What gives the driver a binary semaphore or a
// fence whose signal must have been submitted waits here until it has been: an application presents to its Android window and
// exports sync files, vrcompositor does neither. Vulkan wants everything such a signal depends on to be submitted too, so this wait ends.
static void handed_over(struct device *d)
{
	pthread_mutex_lock(&d->mutex);
	while (d->head)
		pthread_cond_wait(&d->cond, &d->mutex);
	pthread_mutex_unlock(&d->mutex);
}

static VKAPI_ATTR VkResult VKAPI_CALL app_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pi)
{
	struct device *d = device_of(queue);
	PFN_vkQueuePresentKHR next = (PFN_vkQueuePresentKHR)d->gdpa(d->handle, "vkQueuePresentKHR");
	handed_over(d);
	pthread_mutex_lock(&d->queue_mutex);
	VkResult r = next(queue, pi);
	pthread_mutex_unlock(&d->queue_mutex);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL app_QueueBindSparse(VkQueue queue, uint32_t n, const VkBindSparseInfo *bi, VkFence fence)
{
	struct device *d = device_of(queue);
	PFN_vkQueueBindSparse next = (PFN_vkQueueBindSparse)d->gdpa(d->handle, "vkQueueBindSparse");
	handed_over(d);
	pthread_mutex_lock(&d->queue_mutex);
	VkResult r = next(queue, n, bi, fence);
	pthread_mutex_unlock(&d->queue_mutex);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL app_GetSemaphoreFdKHR(VkDevice device, const VkSemaphoreGetFdInfoKHR *info, int *fd)
{
	if (info->handleType == VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT)
		handed_over(device_of(device));
	return GetSemaphoreFdKHR(device, info, fd);
}

static VKAPI_ATTR VkResult VKAPI_CALL app_GetFenceFdKHR(VkDevice device, const VkFenceGetFdInfoKHR *info, int *fd)
{
	struct device *d = device_of(device);
	handed_over(d);
	return ((PFN_vkGetFenceFdKHR)d->gdpa(device, "vkGetFenceFdKHR"))(device, info, fd);
}

// --- entry points ------------------------------------------------------------------------------------

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char *name)
{
	PFN_vkVoidFunction f = device_intercept(name);
	if (!f)
		f = debug_utils_stub(name);
	if (f)
		return f;
	return device_of(device)->gdpa(device, name);
}

static PFN_vkVoidFunction device_intercept(const char *name)
{
#define I(n, fn)                                                                                                       \
	if (strcmp(name, n) == 0)                                                                                      \
		return (PFN_vkVoidFunction)fn;
	I("vkGetDeviceProcAddr", GetDeviceProcAddr)
	I("vkDestroyDevice", DestroyDevice)
	I("vkCreateSemaphore", CreateSemaphore)
	I("vkDestroySemaphore", DestroySemaphore)
	I("vkGetSemaphoreCounterValue", GetSemaphoreCounterValue)
	I("vkGetSemaphoreCounterValueKHR", GetSemaphoreCounterValue)
	I("vkSignalSemaphore", SignalSemaphore)
	I("vkSignalSemaphoreKHR", SignalSemaphore)
	I("vkWaitSemaphores", app_WaitSemaphores)
	I("vkWaitSemaphoresKHR", app_WaitSemaphores)
	I("vkGetSemaphoreFdKHR", app_GetSemaphoreFdKHR)
	I("vkImportSemaphoreFdKHR", ImportSemaphoreFdKHR)
	I("vkQueueSubmit", app_QueueSubmit)
	I("vkQueueBindSparse", app_QueueBindSparse)
	I("vkQueuePresentKHR", app_QueuePresentKHR)
	I("vkGetFenceFdKHR", app_GetFenceFdKHR)
	I("vkQueueWaitIdle", app_QueueWaitIdle)
	I("vkDeviceWaitIdle", app_DeviceWaitIdle)
	I("vkWaitForFences", WaitForFences)
	I("vkAllocateMemory", app_AllocateMemory)
#undef I
	return NULL;
}

#include "quest1_compat_instance.c"

// --- what Android's loader looks for in the library (frameworks/native/vulkan/libvulkan/layers_extensions.cpp) ------

static VkResult give(uint32_t have, const void *from, size_t each, uint32_t *count, void *to)
{
	if (!to) {
		*count = have;
		return VK_SUCCESS;
	}
	uint32_t n = *count < have ? *count : have;
	memcpy(to, from, n * each);
	*count = n;
	return n < have ? VK_INCOMPLETE : VK_SUCCESS;
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t *count, VkLayerProperties *props)
{
	static const VkLayerProperties layer = {LAYER_NAME, VK_API_VERSION_1_1, 1, "SteamVR's shared semaphores on the Adreno 540 driver"};
	return give(1, &layer, sizeof(layer), count, props);
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceLayerProperties(VkPhysicalDevice pd, uint32_t *count, VkLayerProperties *props)
{
	return vkEnumerateInstanceLayerProperties(count, props);
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *count,
                                                                             VkExtensionProperties *props)
{
	// Meta's driver lists VK_EXT_debug_utils until it has opened the GPU once and never after, refusing it even then, and the loader compares with the list of the moment:
	// SteamVR's client makes an instance to look at the GPU, then the application's, which had seen the extension and asks for it: -7
	// (hello_xr, 2026-12-24). It is the layer's own, then: its functions do nothing (quest1_compat_physdev.c), the driver never sees it.
	static const VkExtensionProperties utils = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME, VK_EXT_DEBUG_UTILS_SPEC_VERSION};
	return give(1, &utils, sizeof(utils), count, props);
}

//! Of the layer itself, without a device: what the loader adds to the driver's list and accepts in vkCreateDevice
EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *layer, uint32_t *count,
                                                                           VkExtensionProperties *props)
{
	if (pd)
		return EnumerateDeviceExtensionProperties(pd, layer, count, props);
	static const VkExtensionProperties timeline = {VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, VK_KHR_TIMELINE_SEMAPHORE_SPEC_VERSION};
	return give(1, &timeline, sizeof(timeline), count, props);
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name)
{
	if (!strcmp(name, "vkCreateInstance"))
		return (PFN_vkVoidFunction)app_CreateInstance;
	if (!strcmp(name, "vkCreateDevice"))
		return (PFN_vkVoidFunction)app_CreateDevice;
	return GetInstanceProcAddr(instance, name);
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *name)
{
	return GetDeviceProcAddr(device, name);
}
