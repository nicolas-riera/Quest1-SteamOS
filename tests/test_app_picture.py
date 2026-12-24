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
    r = subprocess.run([exe], capture_output=True, text=True, timeout=20, env=dict(os.environ, QUEST1_DIRECT_SCANOUT="1"))
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


FRAME = r"""
#include "quest1_compat.c"
#include <assert.h>

static unsigned runs[64];
static uintptr_t ran[64][4];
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
static VkDescriptorSet sets[2] = {(VkDescriptorSet)0x5000, (VkDescriptorSet)0x6000};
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
    qmc_reserved(idx); // (its image gets a new frame)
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
        c->set = sets[h];
    }
    pthread_mutex_unlock(&qmc.lock);
}

//! A set of the distortion pass with the places in `has`, written as vrcompositor does; `array`: one binding for all of them
static void make_set(VkDescriptorSet set, unsigned has, bool array, const VkDescriptorImageInfo ii[3])
{
    static uintptr_t handle = 0x99;
    VkDescriptorSetLayoutBinding b[12];
    VkWriteDescriptorSet w[3];
    uint32_t nb = 0, nw = 0;
    for (uint32_t i = 0; i < 8; i++)
        b[nb++] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL, NULL};
    for (uint32_t k = 0; k < (array ? 1 : 3); k++)
        if (has >> k & 1) {
            b[nb++] = (VkDescriptorSetLayoutBinding){9 + k, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, array ? 3 : 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
            w[nw++] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 9 + k, 0, array ? 3 : 1,
                                             VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii[k]};
        }
    b[nb++] = (VkDescriptorSetLayoutBinding){25, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo lc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, nb, b};
    VkDescriptorSetLayout l = (VkDescriptorSetLayout)++handle;
    rm_note_layout(l, &lc);
    VkDescriptorSetAllocateInfo sa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, (VkDescriptorPool)0x77, 1, &l};
    rm_note_sets((VkDevice)0, &sa, &set);
    rm_note_writes(nw, w, 0, NULL);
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

    // what vrcompositor makes and writes: a binding for each picture, 9 to 11, as many as the pipeline was made for (read on the headset),
    // with images and views of any number before them
    assert(qs_enabled());
    VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .extent = {1000, 1200, 1}};
    VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .viewType = VK_IMAGE_VIEW_TYPE_2D};
    for (uintptr_t i = 0; i < 1000; i++) {
        qap_note_image((VkImage)(0x100000 + 64 * i), &ic);
        vc.image = (VkImage)(0x100000 + 64 * i);
        qap_note_view((VkImageView)(0x900000 + 64 * i), &vc);
    }
    VkDescriptorImageInfo ii[2][3];
    for (int h = 0; h < 2; h++)
        for (int k = 0; k < 3; k++) {
            ii[h][k] = (VkDescriptorImageInfo){VK_NULL_HANDLE, (VkImageView)(uintptr_t)(16 * (k + 1) + h), VK_IMAGE_LAYOUT_GENERAL};
            vc.image = (VkImage)(uintptr_t)(0x200000 + 64 * (2 * k + h));
            qap_note_image(vc.image, &ic);
            qap_note_view(ii[h][k].imageView, &vc);
        }
    for (int h = 0; h < 2; h++)
        make_set(sets[h], 7, false, ii[h]);
    // a layout with some of the places has those, and one whose places are one array has them all
    for (unsigned has = 1; has < 8; has++) {
        VkDescriptorSet s = (VkDescriptorSet)(uintptr_t)(0x8000 + 0x100 * has);
        make_set(s, has, false, ii[0]);
        for (uint32_t k = 0; k < 4; k++)
            assert(qap_of_set(s, k).view == (k < 3 && (has >> k & 1) ? ii[0][k].imageView : VK_NULL_HANDLE));
        assert(qap_of_set(s, 0).w == (has & 1 ? 1000u : 0u));
    }
    make_set((VkDescriptorSet)0x7000, 7, true, ii[1]);
    for (uint32_t k = 0; k < 3; k++)
        assert(qap_of_set((VkDescriptorSet)0x7000, k).view == ii[1][k].imageView);

    // eight frames of vrcompositor's own first, looked at as ours: the layer says no before, and yes after
    memset(&qap.app, 0, sizeof(qap.app));
    VkSubmitInfo old = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    for (int i = 0; i < Q1_APP_LEARN; i++) {
        assert(!q1_app_ready(&qap.app, now_ns()));
        frame(cb, 0);
        qmc.cap[0].look = true;
        assert(QueueSubmit((VkQueue)&q, 1, &old, VK_NULL_HANDLE) == VK_SUCCESS);
    }
    drain(d);
    assert(q1_app_ready(&qap.app, now_ns()) && qap.app.w == 1000 && qap.app.h == 1200);
    for (int i = 0; i < 8; i++)
        assert(i >= Q1_APP_LEARN || runs[i] == 1); // (nothing of ours in them)
    memset(runs, 0, sizeof(runs));
    atomic_store(&calls, 0);
    assert(qmc.latest == -1);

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

    // SteamVR's placeholder in the app's place, as it loads and ends: copied like a picture, and no reason to give up
    picture(0, 7, 1);
    vc.image = (VkImage)0x300000;
    ic.extent = (VkExtent3D){1, 1, 1};
    qap_note_image(vc.image, &ic);
    qap_note_view((VkImageView)0x300001, &vc);
    const VkDescriptorImageInfo none = {VK_NULL_HANDLE, (VkImageView)0x300001, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet pw[2];
    for (int h = 0; h < 2; h++)
        pw[h] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, sets[h], 9, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &none};
    rm_note_writes(2, pw, 0, NULL);
    for (int i = 0; i < 2 * Q1_APP_TRIES; i++) {
        frame(cb, i % 4);
        assert(QueueSubmit((VkQueue)&q, 1, &s[1], VK_NULL_HANDLE) == VK_SUCCESS);
        assert(qmc.params[i % 4].buf >= 0 && qmc.params[i % 4].half[0].uv[2] == 1);
        assert(q1_app_ready(&qap.app, now_ns()) && !qap.app.bad && qap.app.w == 1000);
    }
    drain(d);
    assert(runs[3] == 2); // (a copy of it)
    // nor does it make one ready that was not
    qap.app.good = 0;
    for (int i = 0; i < 2 * Q1_APP_LEARN; i++) {
        frame(cb, 0);
        qmc.cap[0].look = true;
        assert(QueueSubmit((VkQueue)&q, 1, &s[1], VK_NULL_HANDLE) == VK_SUCCESS);
    }
    drain(d);
    assert(qap.app.good == 0 && !qap.app.bad);
    qap.app.good = Q1_APP_LEARN;
    qap.app.seen_ns = now_ns();
    for (int h = 0; h < 2; h++)
        pw[h].pImageInfo = &ii[h][0];
    rm_note_writes(2, pw, 0, NULL);
    memset(runs, 0, sizeof(runs));
    atomic_store(&calls, 3);
    const int shown = qmc.latest;

    // a texture that is not known: this frame shows the last picture where it was, and vrcompositor draws the next ones
    frame(cb, 0);
    qap_forget_view((VkImageView)(uintptr_t)(16 * 1 + 1));
    assert(QueueSubmit((VkQueue)&q, 1, &s[1], VK_NULL_HANDLE) == VK_SUCCESS);
    drain(d);
    assert(runs[3] == 1 && qmc.params[0].buf == shown && !q1_app_ready(&qap.app, now_ns()) && qap.app.bad == 1);
    assert(qmc.params[0].half[0].uv[2] == 1 && qmc.params[0].half[0].inside[2] > 0 && qmc.params[0].trivial);
    printf("ok\n");
    return 0;
}
"""
