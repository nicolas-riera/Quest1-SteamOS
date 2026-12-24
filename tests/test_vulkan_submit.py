"""Exercise the layer's real submit and completion workers, with a synchronous driver on the PC."""
import os
import subprocess
import sys
from pathlib import Path

import pytest


def test_submit_progress(root, build_native):
    sdk = Path(os.environ.get("Q1_SDK_DIR", "")) / "Vulkan-Headers" / "include"
    if not sys.platform.startswith("linux") or not (sdk / "vulkan/vulkan.h").exists():
        pytest.skip("needs Linux and Q1_SDK_DIR with the public Vulkan headers")
    src = Path(root) / "src"
    mdp = src / "monado/src/xrt/compositor/main"
    flags = ["-I" + str(d) for d in (sdk, src / "vklayer-steamvr", mdp, mdp / "msm")]
    exe = build_native(DRIVER, lang="c", flags=[*flags, "-pthread", "-ldl", "-lm"])
    for case in ("timeline", "many", "empty", "dead"):
        r = subprocess.run([exe, case], capture_output=True, text=True, timeout=10)
        assert r.returncode == 0, case + ": " + r.stderr


DRIVER = r"""
#define Q1_LOST_NS 300000000ull
#include "quest1_compat.c"
#include <assert.h>

static unsigned seen, expected, fenced, drained, destroyed;
static VkFence app = (VkFence)1;
static VkSemaphore binary = (VkSemaphore)2;

static VkResult make_bin(VkDevice d, const VkSemaphoreCreateInfo *ci, const VkAllocationCallbacks *a, VkSemaphore *s)
{
    *s = binary;
    return VK_SUCCESS;
}

static VkResult no_fence(VkDevice d, const VkFenceCreateInfo *ci, const VkAllocationCallbacks *a, VkFence *f)
{
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

static VkResult idle(VkQueue q)
{
    drained++;
    return VK_SUCCESS;
}

static void destroy_bin(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a)
{
    // The last job now only waits. Without an internal fence it too must retire its GPU work.
    assert(s == binary && drained == 2);
    destroyed++;
}

static VkResult submit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f)
{
    for (uint32_t i = 0; i < n; i++, seen++) {
        assert(s[i].commandBufferCount == 1 && (uintptr_t)s[i].pCommandBuffers[0] == seen + 1);
        if (expected == 2 && seen == 0)
            assert(s[i].signalSemaphoreCount == 1 && s[i].pSignalSemaphores[0] == binary);
        if (expected == 2 && seen == 1)
            assert(s[i].waitSemaphoreCount == 1 && s[i].pWaitSemaphores[0] == binary &&
                   s[i].pWaitDstStageMask[0] == VK_PIPELINE_STAGE_TRANSFER_BIT);
    }
    if (f == app) {
        assert(seen == expected);
        fenced++;
    }
    return VK_SUCCESS;
}

// Another process was to signal a value, and died: what is submitted after goes on all the same, and is held up once
static int dead(void)
{
    static VkCommandBuffer cmds[4] = {(VkCommandBuffer)1, (VkCommandBuffer)2, (VkCommandBuffer)3, (VkCommandBuffer)4};
    struct shared_counter sh = {0};
    struct tsem t = {.handle = (VkSemaphore)3, .refs = 1, .sh = &sh};
    g_sems = &t;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    uint64_t v[4] = {5, 5, 6, 7};
    VkTimelineSemaphoreSubmitInfo b[4];
    VkSubmitInfo s[4];
    expected = 4;
    struct device d = {.mutex = PTHREAD_MUTEX_INITIALIZER, .queue_mutex = PTHREAD_MUTEX_INITIALIZER, .cond = PTHREAD_COND_INITIALIZER,
                       .QueueSubmit = submit, .CreateSemaphore = make_bin, .CreateFence = no_fence, .QueueWaitIdle = idle};
    assert(q1_reg_add(&g_devices, &d) == 0);
    for (int i = 0; i < 4; i++) {
        b[i] = (VkTimelineSemaphoreSubmitInfo){.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, .waitSemaphoreValueCount = 1, .pWaitSemaphoreValues = &v[i]};
        s[i] = (VkSubmitInfo){.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = &b[i], .commandBufferCount = 1, .pCommandBuffers = &cmds[i],
                              .waitSemaphoreCount = 1, .pWaitSemaphores = &t.handle, .pWaitDstStageMask = &stage};
        assert(QueueSubmit((VkQueue)&d.key, 1, &s[i], i == 3 ? app : VK_NULL_HANDLE) == VK_SUCCESS);
    }
    d.stop = true;
    uint64_t t0 = now_ns();
    worker_main(&d);
    uint64_t ms = (now_ns() - t0) / 1000000;
    assert(seen == 4 && fenced == 1 && ms >= 290 && ms < 550);
    completer_main(&d);
    // the value moves: whoever signals it is alive, and is waited for again
    counter_signal(&sh, 8);
    t0 = now_ns();
    assert(!submit_wait(&t, &sh, 9) && now_ns() - t0 > 290000000ull);
    free(g_devices.slot);
    return 0;
}

int main(int argc, char **argv)
{
    if (!strcmp(argv[1], "dead"))
        return dead();
    expected = !strcmp(argv[1], "timeline") ? 2 : !strcmp(argv[1], "many") ? 129 : 0;
    VkSubmitInfo s[129];
    VkCommandBuffer cmds[129];
    for (uintptr_t i = 0; i < expected; i++) {
        cmds[i] = (VkCommandBuffer)(i + 1);
        s[i] = (VkSubmitInfo){.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1,
                              .pCommandBuffers = &cmds[i]};
    }
    struct shared_counter sh = {0};
    struct tsem t = {.handle = (VkSemaphore)3, .refs = 1, .sh = &sh};
    g_sems = &t;
    uint64_t v = 5;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkTimelineSemaphoreSubmitInfo a = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                                       .signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &v};
    VkTimelineSemaphoreSubmitInfo b = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                                       .waitSemaphoreValueCount = 1, .pWaitSemaphoreValues = &v};
    if (expected == 2) {
        s[0].pNext = &a;
        s[0].signalSemaphoreCount = 1;
        s[0].pSignalSemaphores = &t.handle;
        s[1].pNext = &b;
        s[1].waitSemaphoreCount = 1;
        s[1].pWaitSemaphores = &t.handle;
        s[1].pWaitDstStageMask = &stage;
    }
    struct device d = {.mutex = PTHREAD_MUTEX_INITIALIZER, .queue_mutex = PTHREAD_MUTEX_INITIALIZER,
                       .cond = PTHREAD_COND_INITIALIZER, .QueueSubmit = submit, .CreateSemaphore = make_bin,
                       .CreateFence = no_fence, .QueueWaitIdle = idle, .DestroySemaphore = destroy_bin};
    assert(q1_reg_add(&g_devices, &d) == 0);
    assert(QueueSubmit((VkQueue)&d.key, expected, expected ? s : NULL, app) == VK_SUCCESS);
    // Run the worker alone so the first signal stays in flight until its GPU wait is submitted.
    d.stop = true;
    worker_main(&d);
    assert(seen == expected && fenced == 1);
    completer_main(&d);
    assert(!d.inflight && !d.npending && t.refs == 1);
    assert(destroyed == (expected == 2) && sh.value == (expected == 2 ? v : 0));
    free(g_devices.slot);
    return 0;
}
"""
