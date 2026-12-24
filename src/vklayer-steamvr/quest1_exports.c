// quest1_exports.c: the Vulkan functions as symbols, for programs linked with -lvulkan. Included by quest1_vkshim.c.
//
// Steam's CEF, Chromium and SteamVR's compositor open the library and ask vkGetInstanceProcAddr: for them nothing here runs. A
// program that is linked with it (SteamVR's helloxr, 2026-12-24: "undefined symbol: vkGetPhysicalDeviceQueueFamilyProperties")
// needs every function that Khronos' loader exports: quest1_exports.inc, made from the registry by gen_exports.py.
//
// Each symbol calls what vkGetInstanceProcAddr or vkGetDeviceProcAddr of this library gives, from a table per instance and per
// device, filled whole at the first such call: then a call costs one comparison and two loads, no search by name. The table is found by
// the handle's first word, which Android's loader (and Khronos') shares between an instance and its physical devices, and
// between a device, its queues and its command buffers.

#define Q1X(level, kind, ret, name, params, args, first) X_##name,
enum
{
#include "quest1_exports.inc"
	X_COUNT
};
#undef Q1X
#define Q1X(level, kind, ret, name, params, args, first) #name,
static const char *const x_names[X_COUNT] = {
#include "quest1_exports.inc"
};
#undef Q1X
#define Q1X(level, kind, ret, name, params, args, first) #level[0],
static const char x_level[X_COUNT] = {
#include "quest1_exports.inc"
};
#undef Q1X

// What a function that nobody below has answers: Khronos' loader has the symbol too, and a program may call it by mistake.
static void x_missing(int i)
{
	fprintf(stderr, "quest1_vkshim[%d]: %s was called, and the driver has none\n", (int)getpid(), x_names[i]);
}
#define X_ANSWER_R return VK_ERROR_EXTENSION_NOT_PRESENT;
#define X_ANSWER_V
#define X_ANSWER_Z return 0;
#define Q1X(level, kind, ret, name, params, args, first)                                                               \
	static VKAPI_ATTR ret VKAPI_CALL none_##name params                                                            \
	{                                                                                                              \
		x_missing(X_##name);                                                                                   \
		X_ANSWER_##kind                                                                                        \
	}
#include "quest1_exports.inc"
#undef Q1X
#define Q1X(level, kind, ret, name, params, args, first) (PFN_vkVoidFunction)none_##name,
static const PFN_vkVoidFunction x_none[X_COUNT] = {
#include "quest1_exports.inc"
};
#undef Q1X

struct x_table
{
	struct x_table *next; //!< never freed: the list is read without a lock
	void *key;            //!< the handles' first word, NULL: free
	void *handle;         //!< the VkInstance or the VkDevice
	PFN_vkVoidFunction *fn;
};
static struct x_table *x_instances, *x_devices;
static pthread_mutex_t x_lock = PTHREAD_MUTEX_INITIALIZER;

//! A new instance or device. The word of one that is gone may come again: its table is made anew then.
static void x_created(struct x_table **list, void *handle)
{
	void *key = *(void **)handle;
	pthread_mutex_lock(&x_lock);
	struct x_table *t = *list, *spare = NULL;
	for (; t && t->key != key; t = t->next)
		if (!t->key)
			spare = t;
	if (!t)
		t = spare;
	if (t) {
		free(t->fn);
		t->fn = NULL;
		t->handle = handle;
		__atomic_store_n(&t->key, key, __ATOMIC_RELEASE);
	} else if ((t = calloc(1, sizeof(*t)))) {
		t->next = *list;
		t->key = key;
		t->handle = handle;
		__atomic_store_n(list, t, __ATOMIC_RELEASE);
	}
	pthread_mutex_unlock(&x_lock);
}
static struct x_table *x_find(struct x_table **list, const void *handle)
{
	void *key = *(void *const *)handle;
	struct x_table *t = __atomic_load_n(list, __ATOMIC_ACQUIRE);
	while (t && __atomic_load_n(&t->key, __ATOMIC_ACQUIRE) != key)
		t = t->next;
	return t;
}
static void x_gone(struct x_table **list, const void *handle)
{
	struct x_table *t = x_find(list, handle);
	if (t)
		__atomic_store_n(&t->key, NULL, __ATOMIC_RELEASE);
}

static __attribute__((noinline, cold)) const PFN_vkVoidFunction *x_fill(struct x_table **list, const void *handle)
{
	struct x_table *t = x_find(list, handle);
	if (!t)
		return x_none; // not made through this library
	pthread_mutex_lock(&x_lock);
	if (!t->fn) {
		PFN_vkVoidFunction *fn = calloc(X_COUNT, sizeof(*fn));
		for (int i = 0; i < X_COUNT && fn; i++) {
			if (x_level[i] == (list == &x_devices ? 'D' : 'I'))
				fn[i] = list == &x_devices ? vkGetDeviceProcAddr(t->handle, x_names[i])
				                           : vkGetInstanceProcAddr(t->handle, x_names[i]);
			if (!fn[i])
				fn[i] = x_none[i];
		}
		__atomic_store_n(&t->fn, fn, __ATOMIC_RELEASE);
	}
	const PFN_vkVoidFunction *fn = t->fn;
	pthread_mutex_unlock(&x_lock);
	return fn ? fn : x_none;
}
static inline const PFN_vkVoidFunction *x_functions(struct x_table **list, const void *handle)
{
	const struct x_table *t = x_find(list, handle);
	const PFN_vkVoidFunction *fn = t ? __atomic_load_n(&t->fn, __ATOMIC_ACQUIRE) : NULL;
	return __builtin_expect(fn != NULL, 1) ? fn : x_fill(list, handle);
}

#define X_LIST_I (&x_instances)
#define X_LIST_D (&x_devices)
#define Q1X(level, kind, ret, name, params, args, first)                                                               \
	EXPORT VKAPI_ATTR ret VKAPI_CALL name params                                                                   \
	{                                                                                                              \
		return ((ret(VKAPI_PTR *) params)x_functions(X_LIST_##level, first)[X_##name])args;                    \
	}
#include "quest1_exports.inc"
#undef Q1X

EXPORT VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks *alloc)
{
	if (!instance)
		return;
	PFN_vkDestroyInstance f = (PFN_vkDestroyInstance)vkGetInstanceProcAddr(instance, "vkDestroyInstance");
	x_gone(&x_instances, instance);
	f(instance, alloc);
}
EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci,
                                                     const VkAllocationCallbacks *alloc, VkDevice *out)
{
	const struct x_table *t = x_find(&x_instances, pd);
	return ((PFN_vkCreateDevice)vkGetInstanceProcAddr(t ? t->handle : last_instance, "vkCreateDevice"))(pd, ci, alloc, out);
}
EXPORT VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice device, const VkAllocationCallbacks *alloc)
{
	if (!device)
		return;
	PFN_vkDestroyDevice f = (PFN_vkDestroyDevice)vkGetDeviceProcAddr(device, "vkDestroyDevice");
	x_gone(&x_devices, device);
	f(device, alloc);
}
