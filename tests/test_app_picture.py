"""The picture of a VR app that runs on the headset, given to Monado by the layer (src/vklayer-steamvr/quest1_appcopy.c, quest1_compose.c):
the copy on a PC's software driver, and what a frame's submission makes of vrcompositor's uniforms."""
import glob
import os
import subprocess
import sys
from pathlib import Path

import pytest


@pytest.fixture
def headers(root):
    sdk = Path(os.environ.get("Q1_SDK_DIR", "")) / "Vulkan-Headers" / "include"
    if not sys.platform.startswith("linux") or not (sdk / "vulkan/vulkan.h").exists():
        pytest.skip("needs Linux and Q1_SDK_DIR with the public Vulkan headers")
    src = Path(root) / "src"
    mdp = src / "monado/src/xrt/compositor/main"
    return ["-I" + str(d) for d in (sdk, src / "vklayer-steamvr", mdp, mdp / "msm")]


def test_the_copy(root, build_native, headers):
    icd = sorted(glob.glob("/usr/share/vulkan/icd.d/lvp_icd*.json"))
    loader = sorted(glob.glob("/usr/lib/*/libvulkan.so.1"))
    if not icd or not loader:
        pytest.skip("needs a Vulkan loader and Mesa's lavapipe (mesa-vulkan-drivers)")
    code = (Path(root) / "src/vklayer-steamvr/test_appcopy_gpu.c").read_text(encoding="utf-8")
    exe = build_native(code, lang="c", flags=[*headers, "-DQD_MAX_IMAGES=4", loader[0]])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=120,
                       env=dict(os.environ, VK_DRIVER_FILES=icd[0], VK_ICD_FILENAMES=icd[0], LP_NUM_THREADS="2"))
    if r.returncode == 77:
        pytest.skip("no Vulkan device")
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


def test_the_frames_submission(build_native, headers):
    exe = build_native(FRAME, lang="c", flags=[*headers, "-pthread", "-ldl", "-lm"])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=20)
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


FRAME = r"""
#include "quest1_compat.c"
#include <assert.h>

static unsigned runs[8];
static uintptr_t ran[8][4];
static atomic_uint calls;
static int nothing(void) { return 0; }
static PFN_vkVoidFunction any(VkDevice d, const char *name) { return (PFN_vkVoidFunction)nothing; }
static VkResult submit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f)
{
    const unsigned k = atomic_load(&calls);
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t c = 0; c < s[i].commandBufferCount; c++)
            ran[k][runs[k]++] = (uintptr_t)s[i].pCommandBuffers[c];
    atomic_fetch_add(&calls, 1);
    return VK_SUCCESS;
}
static uint8_t L[2800];
static float F[2][76], B[2][100];
static VkResult map(VkDevice d, VkDeviceMemory m, VkDeviceSize o, VkDeviceSize s, VkMemoryMapFlags f, void **p)
{
    *p = B;
    return VK_SUCCESS;
}
static void put(size_t at, uint32_t v) { memcpy(L + at, &v, 4); }
//! Picture k of the ring, for the eye `its`, seen in both eyes with u0..u1 as its bounds' sides
static void picture(int k, uint32_t its, float u1)
{
    const size_t lb = 16 + (size_t)k * 928;
    put(lb + 8, its);
    put(lb + 12, 2); // a key colour: a stream's alone is keyed
    for (int e = 0; e < 2; e++) {
        float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        memcpy(L + lb + 32 + e * 448, m, sizeof(m));
        memcpy(L + lb + 32 + e * 448 + 256, m, sizeof(m));
        float bd[16] = {0};
        bd[1] = 0, bd[5] = 0, bd[9] = u1, bd[13] = 1; // min and max (row-major: column 1)
        bd[10] = u1 / 2, bd[14] = .5f;
        memcpy(L + lb + 32 + e * 448 + 384, bd, sizeof(bd));
    }
}
static void frame(VkCommandBuffer cb, int idx)
{
    pthread_mutex_lock(&qmc.lock);
    memset(&qmc.cap[0], 0, sizeof(qmc.cap[0]));
    qmc.cap[0].cb = cb;
    qmc.cap[0].idx = idx;
    qmc.cap[0].app = qmc.cap[0].empty = true;
    for (int h = 0; h < 2; h++) {
        struct qmc_half_cap *c = &qmc.cap[0].half[h];
        c->have = true;
        memcpy(c->frame, F[h], sizeof(c->frame));
        c->layers = L;
        c->b3mem = 5;
        c->b3off = h * sizeof(B[0]);
        for (int k = 0; k < 3; k++)
            c->tex[k] = (struct qap_tex){(VkImageView)(uintptr_t)(16 * (k + 1) + h), VK_IMAGE_LAYOUT_GENERAL, 1000, 1200};
    }
    pthread_mutex_unlock(&qmc.lock);
}

int main(void)
{
    struct device *d = calloc(1, sizeof(*d));
    assert(q1_reg_add(&g_devices, d) == 0);
    d->gdpa = any;
    d->QueueSubmit = submit;
    d->MapMemory = map;
    pthread_mutex_init(&d->mutex, NULL);
    pthread_mutex_init(&d->queue_mutex, NULL);
    pthread_cond_init(&d->cond, NULL);
    struct { void *key; } q = {d->key}, c1 = {d->key}, c2 = {d->key};
    VkCommandBuffer cb = (VkCommandBuffer)&c1, other = (VkCommandBuffer)&c2;
    pthread_create(&d->worker, NULL, worker_main, d);
    pthread_create(&d->completer, NULL, completer_main, d);

    atomic_store(&qmc_219, 1);
    qap.tried = qap.ok = true;
    qap.device = d->handle;
    for (int i = 0; i < QAP_FRAMES; i++)
        qap.cb[i] = (VkCommandBuffer)(uintptr_t)(100 + i);
    uint32_t buf[2];
    q1_app_size(1000, 1200, 1500, 1664, qap.eye, buf);
    qmc.w = buf[0], qmc.h = buf[1], qmc.n = 4, qmc.of_app = true;
    for (int i = 0; i < 4; i++)
        qmc.b[i].fb = (VkFramebuffer)(uintptr_t)(i + 1);
    for (int i = 0; i < 20; i++)
        q1_app_look(&qap.app, true, 1000, 1200, now_ns());
    for (int h = 0; h < 2; h++) {
        uint32_t e = h, own = 0, its = 7;
        memcpy(&F[h][72], &e, 4);
        F[h][48] = F[h][49] = F[h][50] = F[h][52] = F[h][53] = F[h][54] = 1;
        for (int k = 0; k < 4; k++)
            B[h][5 * k] = B[h][64 + 5 * k] = 1;
        memcpy(&B[h][96], &own, 4);
        memcpy(&B[h][97], &its, 4);
    }
    picture(0, 7, 1);
    picture(2, 7, .5f);
    put(0, 2); // the newest

    // the copy runs right after vrcompositor's commands, in the same batch, and the last batch stays as it is
    frame(cb, 1);
    VkCommandBuffer three = other;
    VkSubmitInfo s[3] = {{VK_STRUCTURE_TYPE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SUBMIT_INFO}};
    s[0].commandBufferCount = s[1].commandBufferCount = s[2].commandBufferCount = 1;
    s[0].pCommandBuffers = s[2].pCommandBuffers = &three;
    s[1].pCommandBuffers = &cb;
    assert(QueueSubmit((VkQueue)&q, 3, s, VK_NULL_HANDLE) == VK_SUCCESS);
    drain(d);
    assert(runs[0] == 4 && ran[0][0] == (uintptr_t)other && ran[0][1] == (uintptr_t)cb && ran[0][2] == 100 && ran[0][3] == (uintptr_t)other);
    const struct q1d_stream *st = &qmc.params[1];
    assert(st->buf >= 0 && st->buf == qmc.latest && qmc.img_buf[1] == st->buf);
    assert(st->empty && st->srgb == 1 && st->trivial && st->key == 0);
    for (int h = 0; h < 2; h++) {
        const float top = (float)q1_app_row(h, 1200) / qmc.h;
        assert(st->half[h].uv[2] == .5f); // (picture 2's)
        assert(fabsf(st->half[h].uv[1] - top) < 1e-5f && fabsf(st->half[h].uv[3] - top - 1200.f / qmc.h) < 1e-5f);
        assert(st->half[h].place[2] <= st->half[h].place[0]);
        assert(st->half[h].h[0] == 1 && st->half[h].h[4] == 1 && st->half[h].h[8] == 1);
    }
    const int first = st->buf;

    // the newest is another eye's: the frame's own
    put(16 + 2 * 928 + 8, 6);
    frame(cb, 2);
    assert(QueueSubmit((VkQueue)&q, 1, &s[1], VK_NULL_HANDLE) == VK_SUCCESS);
    drain(d);
    assert(runs[1] == 2 && ran[1][1] == 101 && qmc.params[2].half[0].uv[2] == 1 && qmc.params[2].buf != first);
    const int second = qmc.params[2].buf;

    // no picture for a frame: the last one, no copy
    memset(L + 16, 0, 928);
    put(16 + 8, 7);
    frame(cb, 3);
    assert(QueueSubmit((VkQueue)&q, 1, &s[1], VK_NULL_HANDLE) == VK_SUCCESS);
    drain(d);
    assert(runs[2] == 1 && qmc.params[3].buf == second && qmc.params[3].half[1].uv[2] == 1);
    assert(q1_app_ready(&qap.app, now_ns()));

    // a texture that is not known: vrcompositor draws the next ones
    picture(0, 7, 1);
    frame(cb, 0);
    qmc.cap[0].half[1].tex[0].view = VK_NULL_HANDLE;
    assert(QueueSubmit((VkQueue)&q, 1, &s[1], VK_NULL_HANDLE) == VK_SUCCESS);
    drain(d);
    assert(runs[3] == 1 && qmc.params[0].buf == -1 && !q1_app_ready(&qap.app, now_ns()));
    printf("ok\n");
    return 0;
}
"""
