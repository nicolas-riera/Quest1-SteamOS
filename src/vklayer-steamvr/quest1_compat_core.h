// quest1_compat_core.h: what every build of the layer has first: threads' priorities, the clock, the advertised extensions, the live
// instances and devices. For quest1_compat.c (SteamVR and its clients on this system) and quest1_android.c (an Android application
// in Lepton, issue #94), which both define LOG and init_fake.
#ifndef QUEST1_COMPAT_CORE_H
#define QUEST1_COMPAT_CORE_H

//! Highest real-time priority SteamVR's threads keep. vrcompositor makes its RenderThread and SignalThread SCHED_RR 99
//! (it has CAP_SYS_NICE, as on desktop Linux); its RenderThread works several ms a frame on cores 4-6. Monado's vsync
//! thread (warp and commit, FIFO 98) and the MDP's display kernel thread (FIFO 97) must run the moment they wake:
//! behind those threads they woke up to 6 ms late while Steam worked, and the view trembled (worn, 2026-11-08).
//! Above Meta's tracking threads (FIFO 48 and 49) and every normal thread still.
#define Q1_RT_MAX 50

//! The calling thread made real-time (SCHED_RR prio) if it is not already. The layer's own threads on the frame's path
//! (vrcompositor's submissions, their completion, the frame handed to Monado, its commits' fences) work well under
//! 1 ms a frame each but ran as normal threads: under Steam's load (load average ~10) a frame done in time could reach
//! Monado after its warp had started, and the panels showed the previous frame again (2026-11-09).
static void q1_realtime(const char *who, int prio)
{
	int policy;
	struct sched_param sp;
	if (strcmp(program_invocation_short_name, "vrcompositor") != 0 || // not the dashboard's or other clients'
	    (pthread_getschedparam(pthread_self(), &policy, &sp) == 0 && policy != SCHED_OTHER))
		return;
	sp.sched_priority = prio;
	int e = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
	LOG("%s: SCHED_RR %d: %s\n", who, prio, e ? strerror(e) : "ok");
}

//! The calling thread's real-time priority brought down to Q1_RT_MAX, once per thread. Called from the Vulkan entry
//! points SteamVR's real-time threads use.
static void q1_rt_cap(void)
{
	static __thread bool done;
	if (done)
		return;
	done = true;
	int policy;
	struct sched_param sp;
	if (pthread_getschedparam(pthread_self(), &policy, &sp) != 0 || policy == SCHED_OTHER ||
	    sp.sched_priority <= Q1_RT_MAX)
		return;
	int was = sp.sched_priority;
	sp.sched_priority = Q1_RT_MAX;
	char name[16] = "";
	pthread_getname_np(pthread_self(), name, sizeof(name));
	int e = pthread_setschedparam(pthread_self(), policy, &sp);
	LOG("%s: real-time priority %d -> %d: %s\n", name, was, Q1_RT_MAX, e ? strerror(e) : "ok");
}

static uint64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

//! How long ago `t` was stored by whichever thread; 0 for a moment ago. The stored time is read first: `now_ns() - atomic_load(t)` reads the clock first,
//! and a store between the two gave 2^64 less a little, "long ago", at random (found by review on 2026-12-24: a stream's pictures went back to
//! vrcompositor's frames for 50 ms that way).
static inline uint64_t ns_since(const _Atomic uint64_t *t)
{
	const uint64_t then = atomic_load(t), now = now_ns();
	return now > then ? now - then : 0;
}

// --- advertised extensions ------------------------------------------------------------------------

static char fake_names[16][VK_MAX_EXTENSION_NAME_SIZE];
static uint32_t fake_spec[16];
static uint32_t fake_count;
static pthread_once_t fake_once = PTHREAD_ONCE_INIT;
static void init_fake(void); //!< fills them: each build has its own

static bool is_fake(const char *name)
{
	pthread_once(&fake_once, init_fake);
	for (uint32_t i = 0; i < fake_count; i++)
		if (strcmp(fake_names[i], name) == 0)
			return true;
	return false;
}

// --- dispatch ----------------------------------------------------------------------------------------

static inline void *key_of(const void *dispatchable) { return *(void **)dispatchable; }

struct instance
{
	void *key;
	VkInstance handle;
	PFN_vkGetInstanceProcAddr gipa;
	PFN_vkDestroyInstance DestroyInstance;
	PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties;
	PFN_vkGetPhysicalDeviceFeatures2 GetPhysicalDeviceFeatures2;
	PFN_vkGetPhysicalDeviceProperties2 GetPhysicalDeviceProperties2;
	PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties;
	PFN_vkGetPhysicalDeviceExternalSemaphoreProperties GetPhysicalDeviceExternalSemaphoreProperties;
	PFN_vkGetPhysicalDeviceFormatProperties2 GetPhysicalDeviceFormatProperties2;
	PFN_vkGetPhysicalDeviceImageFormatProperties2 GetPhysicalDeviceImageFormatProperties2;
};

struct submit_job;

struct device
{
	void *key;
	VkDevice handle;
	PFN_vkGetDeviceProcAddr gdpa;
	PFN_vkDestroyDevice DestroyDevice;
	PFN_vkCreateSemaphore CreateSemaphore;
	PFN_vkDestroySemaphore DestroySemaphore;
	PFN_vkQueueSubmit QueueSubmit;
	PFN_vkQueueWaitIdle QueueWaitIdle;
	PFN_vkCreateShaderModule CreateShaderModule;
	PFN_vkDestroyShaderModule DestroyShaderModule;
	PFN_vkCreateImage CreateImage;
	PFN_vkAllocateMemory AllocateMemory;
	PFN_vkGetImageSubresourceLayout GetImageSubresourceLayout;
	PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
	PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout;
	PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout;
	PFN_vkDestroyPipelineLayout DestroyPipelineLayout;
	PFN_vkCreatePipelineLayout CreatePipelineLayout;
	PFN_vkDestroyPipeline DestroyPipeline;
	PFN_vkCreateRenderPass CreateRenderPass;
	PFN_vkCreateComputePipelines CreateComputePipelines;
	PFN_vkDeviceWaitIdle DeviceWaitIdle;
	PFN_vkGetQueryPoolResults GetQueryPoolResults;
	PFN_vkDestroyQueryPool DestroyQueryPool;
	PFN_vkCreateFence CreateFence;
	PFN_vkDestroyFence DestroyFence;
	PFN_vkWaitForFences WaitForFences;
	PFN_vkResetFences ResetFences;
	PFN_vkGetFenceStatus GetFenceStatus;
	PFN_vkGetSemaphoreFdKHR GetSemaphoreFdKHR;
	PFN_vkImportSemaphoreFdKHR ImportSemaphoreFdKHR;
	PFN_vkCmdUpdateBuffer CmdUpdateBuffer;
	PFN_vkCmdBindIndexBuffer CmdBindIndexBuffer;
	PFN_vkCmdCopyBuffer CmdCopyBuffer;
	PFN_vkBindBufferMemory BindBufferMemory;
	PFN_vkBindBufferMemory2 BindBufferMemory2;
	PFN_vkBindImageMemory BindImageMemory;
	PFN_vkBindImageMemory2 BindImageMemory2;
	// venus NV12 as an external format (quest1_modifier.c)
	PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements;
	PFN_vkGetImageMemoryRequirements2 GetImageMemoryRequirements2, GetImageMemoryRequirements2KHR;
	PFN_vkCreateImageView CreateImageView;
	PFN_vkCreateSamplerYcbcrConversion CreateSamplerYcbcrConversion, CreateSamplerYcbcrConversionKHR;
	PFN_vkMapMemory MapMemory;
	PFN_vkUnmapMemory UnmapMemory;
	PFN_vkFreeMemory FreeMemory;
	PFN_vkCreateBuffer CreateBuffer;
	PFN_vkDestroyBuffer DestroyBuffer;
	PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
	PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
	PFN_vkFreeCommandBuffers FreeCommandBuffers;
	PFN_vkDestroyCommandPool DestroyCommandPool;
	PFN_vkResetCommandBuffer ResetCommandBuffer;
	PFN_vkResetCommandPool ResetCommandPool;
	PFN_vkBeginCommandBuffer BeginCommandBuffer;
	VkPhysicalDeviceMemoryProperties memprops; //!< for the vkCmdUpdateBuffer staging (ub_*)
	void *fx;              //!< Facet emulation state (quest1_facet.c)
	void *pc;              //!< the pipeline cache on disk (quest1_compat_pcache.c)
	bool has_q0;           //!< first queue family of vkCreateDevice, for one-shot submissions
	uint32_t q0_family;
	bool second_queue;     //!< the family has one more queue than was asked for, the layer's (quest1_live.c)

	// submission worker (all queues of the device, in call order)
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	struct submit_job *head, *tail;       //!< waiting to be submitted
	struct submit_job *done_head, *done_tail; //!< submitted, GPU completion pending
	uint32_t inflight;                     //!< jobs not completed yet
	bool stop;
	pthread_t worker, completer;
	pthread_mutex_t queue_mutex; //!< serialises real queue calls with the app's
	VkFence fence_pool[32];
	uint32_t fence_pool_count;

	// timeline signals of submitted, not yet completed jobs, each with a binary semaphore the GPU
	// also signals: a later wait on them from this process becomes a GPU wait (under mutex)
	struct timeline_op *pending[256];
	uint32_t npending;
	uint64_t stat_since, gpu_waits, cpu_waits, cpu_wait_ns;
};

// Live instances and devices, under g_lock. They grow as needed (quest1_registry.h says why: a fixed table of 8
// crashed Steam's browser after a few SteamVR restarts).
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct q1_registry g_instances, g_devices;
// The next layer's vkGetInstanceProcAddr, the same for every instance of the process: what an instance the layer has
// no record of is still resolved with, rather than NULL.
static PFN_vkGetInstanceProcAddr g_next_gipa;

static struct instance *instance_of(const void *dispatchable)
{
	void *k = key_of(dispatchable);
	pthread_mutex_lock(&g_lock);
	struct instance *r = NULL;
	for (int i = 0; i < g_instances.cap; i++) {
		struct instance *in = q1_reg_at(&g_instances, i);
		if (in && in->key == k)
			r = in;
	}
	pthread_mutex_unlock(&g_lock);
	return r;
}

/// Any live instance (the first recorded), or NULL.
static struct instance *any_instance(void)
{
	pthread_mutex_lock(&g_lock);
	struct instance *r = NULL;
	for (int i = 0; i < g_instances.cap && !r; i++)
		r = q1_reg_at(&g_instances, i);
	pthread_mutex_unlock(&g_lock);
	return r;
}

/// The instance of a physical device. When its mark is no instance's we know, the first one's functions, and a line in the log: a Quest
/// game's engine on ANGLE died here instead at its start (2026-12-24, SIGSEGV in vkEnumerateDeviceExtensionProperties, called by
/// SteamVR's client), most likely of the heap that Android's loader had spoilt (quest1_names.h).
static struct instance *instance_of_pd(VkPhysicalDevice pd)
{
	struct instance *in = instance_of(pd);
	static bool said;
	if (!in && (in = any_instance()) && !said) {
		said = true;
		LOG("physical device %p (mark %p) is of no instance recorded: taken for one of the first\n", (void *)pd, key_of(pd));
	}
	return in;
}

static struct device *device_of(const void *dispatchable)
{
	void *k = key_of(dispatchable);
	pthread_mutex_lock(&g_lock);
	struct device *r = NULL;
	for (int i = 0; i < g_devices.cap; i++) {
		struct device *d = q1_reg_at(&g_devices, i);
		if (d && d->key == k)
			r = d;
	}
	pthread_mutex_unlock(&g_lock);
	return r;
}

#endif
