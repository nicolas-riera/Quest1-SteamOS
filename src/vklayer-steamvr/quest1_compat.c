// VK_LAYER_QUEST1_steamvr_compat: lets SteamVR's vrcompositor (and vrclient in apps) run on the
// Adreno 540 Qualcomm blob, which lacks some extensions it requires (docs/steamvr-port.md §8,
// docs/adreno-vk-extensions.md).
//
// - Timeline semaphores (VK_KHR_timeline_semaphore) are emulated, including OPAQUE_FD export and
//   import across processes: each timeline semaphore is a 64-bit counter in a memfd page, waited
//   on with a futex. The blob only knows binary semaphores, so queue submissions go through one
//   worker thread per device that resolves timeline waits on the CPU, submits, and a completion
//   thread bumps the counters once the GPU work (an internal fence) is done.
// - Extensions only required by name on vrcompositor's default path are advertised and then
//   removed from vkCreateDevice: VK_EXT_shader_viewport_index_layer, VK_EXT_extended_dynamic_state3
//   (their entry points become no-ops). The others the blob implements but hides are enabled with
//   device/qgl_config.txt instead.
//
// Active only with QUEST1_STEAMVR_COMPAT=1 (implicit layer manifest enable_environment).
// QUEST1_COMPAT_FAKE_EXTS overrides the advertised list (comma separated).
#define _GNU_SOURCE
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "quest1_appring.h"
#include "quest1_import_twin.h"
#include "quest1_sets.h"
#include "quest1_logcap.h"
#include "quest1_registry.h"
#include "quest1_blackhold.h"
#include "quest1_repeat.h"
#include "quest1_names.h"

#define LAYER_NAME "VK_LAYER_QUEST1_steamvr_compat"
#define EXPORT __attribute__((visibility("default")))

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// the log also goes to /tmp/quest1-compat-<program>.log: when Steam starts SteamVR, stderr is a socket. Nothing at all
// with `quest1-log off`, and the file capped (quest1_logcap.h, issue #116).
static FILE *log_file;
static char log_path[128];
static bool log_on;
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static void log_open(void)
{
	log_on = q1_log_enabled(Q1_LOG_CONF);
	if (!log_on)
		return;
	snprintf(log_path, sizeof(log_path), "/tmp/quest1-compat-%s.log", program_invocation_short_name);
	log_file = fopen(log_path, "a");
	if (log_file)
		setvbuf(log_file, NULL, _IOLBF, 0);
}

static void logf_(const char *fmt, ...)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, log_open);
	if (!log_on)
		return;
	va_list ap;
	va_start(ap, fmt);
	pthread_mutex_lock(&log_lock); // the file may be swapped for a new one (q1_log_cap)
	log_file = q1_log_cap(log_file, log_path, Q1_LOG_CAP);
	if (log_file) {
		va_list ap2;
		va_copy(ap2, ap);
		vfprintf(log_file, fmt, ap2);
		va_end(ap2);
	}
	pthread_mutex_unlock(&log_lock);
	fprintf(stderr, "[quest1_compat] ");
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}
#define LOG(...) logf_(__VA_ARGS__)

#define Q1_APP_LAYER 0 // every process of SteamVR and Steam; 1: an Android application (quest1_android.c)
#include "quest1_compat_core.h"

static bool fx_enabled(void); // quest1_facet.c
static bool qdb_front(void);  // quest1_dmabuf.c

// --- advertised extensions ------------------------------------------------------------------------

static const char *default_fake[] = {
    VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME,
    VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME,
    VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME,
    // vrcompositor requires these; it never presents through a swapchain as a virtual display
    VK_KHR_PRESENT_ID_EXTENSION_NAME,
    VK_KHR_PRESENT_WAIT_EXTENSION_NAME,
    // without it vrcompositor's vblank thread has no event source and busy-loops a whole core
    VK_EXT_DISPLAY_CONTROL_EXTENSION_NAME,
};
static const uint32_t default_fake_spec[] = {
    VK_KHR_TIMELINE_SEMAPHORE_SPEC_VERSION,
    VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_SPEC_VERSION,
    VK_EXT_EXTENDED_DYNAMIC_STATE_3_SPEC_VERSION,
    VK_KHR_PRESENT_ID_SPEC_VERSION,
    VK_KHR_PRESENT_WAIT_SPEC_VERSION,
    VK_EXT_DISPLAY_CONTROL_SPEC_VERSION,
};

static void init_fake(void)
{
	const char *env = getenv("QUEST1_COMPAT_FAKE_EXTS");
	if (env == NULL) {
		for (unsigned i = 0; i < sizeof(default_fake) / sizeof(default_fake[0]); i++) {
			snprintf(fake_names[fake_count], VK_MAX_EXTENSION_NAME_SIZE, "%s", default_fake[i]);
			fake_spec[fake_count++] = default_fake_spec[i];
		}
		if (fx_enabled()) { // SteamVR's Facet renderer (quest1_facet.c)
			snprintf(fake_names[fake_count], VK_MAX_EXTENSION_NAME_SIZE, "%s", VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
			fake_spec[fake_count++] = VK_KHR_DYNAMIC_RENDERING_SPEC_VERSION;
			snprintf(fake_names[fake_count], VK_MAX_EXTENSION_NAME_SIZE, "%s", VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME);
			fake_spec[fake_count++] = VK_EXT_HOST_QUERY_RESET_SPEC_VERSION;
		}
		if (qdb_front()) { // Steam Link VR's dma-buf frames (quest1_dmabuf.c)
			snprintf(fake_names[fake_count], VK_MAX_EXTENSION_NAME_SIZE, "%s",
			         VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
			fake_spec[fake_count++] = VK_EXT_EXTERNAL_MEMORY_DMA_BUF_SPEC_VERSION;
			snprintf(fake_names[fake_count], VK_MAX_EXTENSION_NAME_SIZE, "%s",
			         VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME);
			fake_spec[fake_count++] = VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_SPEC_VERSION;
		}
		return;
	}
	char buf[1024];
	snprintf(buf, sizeof(buf), "%s", env);
	for (char *save, *t = strtok_r(buf, ",", &save); t && fake_count < 16; t = strtok_r(NULL, ",", &save)) {
		snprintf(fake_names[fake_count], VK_MAX_EXTENSION_NAME_SIZE, "%s", t);
		fake_spec[fake_count++] = 1;
	}
}

// The rest of the layer, in this order (one translation unit: everything below is included here):
#include "quest1_compat_timeline.c"
#include "quest1_ringwrap.c"
#include "quest1_compat_submit.c"
#include "quest1_compat_physdev.c"

// --- simulated direct-mode display for vrcompositor ----------------------------------------------------

#include "quest1_display.c"
#include "quest1_facet.c"
#include "quest1_dmabuf.c"
#include "quest1_modifier.c"

#include "quest1_compat_sync.c"
#include "quest1_compat_queryresults.c"
#include "quest1_compat_spirv.c"
#include "quest1_compat_cmdbuf.c"
#include "quest1_compat_ring.c"
#include "quest1_compat_memory.c"
#include "quest1_compat_modules.c"
#include "quest1_compat_pipelines.c"
#include "quest1_compat_descriptors.c"
#include "quest1_gpu_ring.h"
#if !Q1_APP_LAYER
#include "quest1_ctxring.c"
#else
static void qcr_begin(void) {}
static bool qcr_end(void) { return false; }
#endif
#include "quest1_compat_device.c"
#include "quest1_compat_entries.c"
#include "quest1_compat_instance.c"
