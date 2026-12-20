"""An Adreno fence wait can run before the layer's worker has submitted that fence."""
import os
import subprocess
import sys
from pathlib import Path

import pytest


def test_wait_for_submission(root, build_native):
    sdk = Path(os.environ.get("Q1_SDK_DIR", "")) / "Vulkan-Headers" / "include"
    if not sys.platform.startswith("linux") or not (sdk / "vulkan/vulkan.h").exists():
        pytest.skip("needs Linux and Q1_SDK_DIR with the public Vulkan headers")
    src = Path(root) / "src"
    mdp = src / "monado/src/xrt/compositor/main"
    flags = ["-I" + str(d) for d in (sdk, src / "vklayer-steamvr", mdp, mdp / "msm")]
    exe = build_native(DRIVER, lang="c", flags=[*flags, "-pthread", "-ldl", "-lm"])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=10)
    assert r.returncode == 0, r.stderr


DRIVER = r"""
#include "quest1_compat.c"
#include <assert.h>

static VkFence first = (VkFence)1, ready = (VkFence)2, last = (VkFence)3;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static VkFence in_driver, released;
static unsigned calls, polls;

// Hold the real worker in the driver. The application can queue more work while the first submit is here.
static VkResult submit(VkQueue q, uint32_t n, const VkSubmitInfo *info, VkFence f)
{
    pthread_mutex_lock(&lock);
    in_driver = f;
    pthread_cond_broadcast(&cv);
    while (released != f)
        pthread_cond_wait(&cv, &lock);
    pthread_mutex_unlock(&lock);
    return VK_SUCCESS;
}

static VkResult status(VkDevice d, VkFence f)
{
    if (f == (VkFence)4)
        return polls++ ? VK_SUCCESS : VK_NOT_READY;
    if (f == (VkFence)5)
        return VK_ERROR_DEVICE_LOST;
    return f == ready || f == released ? VK_SUCCESS : VK_NOT_READY;
}

static VkResult wait_fences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout)
{
    // Like the blob, immediately time out on a fence not yet submitted.
    calls++;
    return status(d, f[0]) == VK_SUCCESS ? VK_SUCCESS : VK_TIMEOUT;
}

static void advance(VkFence release, VkFence until)
{
    pthread_mutex_lock(&lock);
    released = release;
    pthread_cond_broadcast(&cv);
    while (until && in_driver != until)
        pthread_cond_wait(&cv, &lock);
    pthread_mutex_unlock(&lock);
}

int main(void)
{
    struct device d = {.mutex = PTHREAD_MUTEX_INITIALIZER, .queue_mutex = PTHREAD_MUTEX_INITIALIZER,
                       .QueueSubmit = submit, .GetFenceStatus = status, .WaitForFences = wait_fences};
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&d.cond, &attr);
    pthread_condattr_destroy(&attr);
    assert(q1_reg_add(&g_devices, &d) == 0);
    VkQueue q = (VkQueue)&d.key;
    VkDevice device = (VkDevice)&d.key;
    assert(pthread_create(&d.worker, NULL, worker_main, &d) == 0);
    assert(pthread_create(&d.completer, NULL, completer_main, &d) == 0);
    assert(QueueSubmit(q, 0, NULL, first) == VK_SUCCESS);
    advance(VK_NULL_HANDLE, first);
    assert(QueueSubmit(q, 0, NULL, last) == VK_SUCCESS);

    VkFence pair[] = {first, ready};
    const uint64_t ms = 1000000;
    assert(WaitForFences(device, 1, &first, VK_TRUE, 0) == VK_TIMEOUT);
    assert(WaitForFences(device, 2, pair, VK_FALSE, 0) == VK_SUCCESS);
    uint64_t start = now_ns();
    assert(WaitForFences(device, 2, pair, VK_TRUE, ms) == VK_TIMEOUT);
    assert(now_ns() - start >= ms);
    start = now_ns();
    assert(WaitForFences(device, 1, &last, VK_TRUE, ms) == VK_TIMEOUT);
    assert(now_ns() - start >= ms);
    // The other GPU fence can finish without a signal on the submit queue's condition variable.
    pair[1] = (VkFence)4;
    assert(WaitForFences(device, 2, pair, VK_FALSE, UINT64_MAX) == VK_SUCCESS);
    assert(polls == 2);
    pair[1] = (VkFence)5;
    assert(WaitForFences(device, 2, pair, VK_FALSE, ms) == VK_ERROR_DEVICE_LOST);
    assert(!calls);
    assert(WaitForFences(device, 1, &ready, VK_TRUE, 0) == VK_SUCCESS && calls == 1);
    advance(first, last);
    assert(WaitForFences(device, 1, &first, VK_TRUE, 10 * ms) == VK_SUCCESS);
    advance(last, VK_NULL_HANDLE);
    assert(WaitForFences(device, 1, &last, VK_TRUE, UINT64_MAX) == VK_SUCCESS);
    drain(&d);
    pthread_mutex_lock(&d.mutex);
    d.stop = true;
    pthread_cond_broadcast(&d.cond);
    pthread_mutex_unlock(&d.mutex);
    pthread_join(d.worker, NULL);
    pthread_join(d.completer, NULL);
    free(g_devices.slot);
    return 0;
}
"""
