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


@pytest.mark.parametrize("program", ["test_appcopy_gpu.c", "test_walls_gpu.c"])
def test_the_copy(root, build_native, headers, program):
    icd = sorted(glob.glob("/usr/share/vulkan/icd.d/lvp_icd*.json"))
    loader = sorted(glob.glob("/usr/lib/*/libvulkan.so.1"))
    if not icd or not loader:
        pytest.skip("needs a Vulkan loader and Mesa's lavapipe (mesa-vulkan-drivers)")
    code = (Path(root) / "src/vklayer-steamvr" / program).read_text(encoding="utf-8")
    exe = build_native(code, lang="c", flags=[*headers, "-DQD_MAX_IMAGES=4", loader[0], "-lm"])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=120,
                       env=dict(os.environ, VK_DRIVER_FILES=icd[0], VK_ICD_FILENAMES=icd[0], LP_NUM_THREADS="2"))
    if r.returncode == 77:
        pytest.skip("no Vulkan device")
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


def test_the_controllers(root, build_native, headers):
    """A hand, its laser and the dot on a panel: from vrcompositor's draws to the layer's own picture of them, for another pose of the hand and the head,
    against what a ray from the eye meets at each pixel."""
    icd = sorted(glob.glob("/usr/share/vulkan/icd.d/lvp_icd*.json"))
    loader = sorted(glob.glob("/usr/lib/*/libvulkan.so.1"))
    if not icd or not loader:
        pytest.skip("needs a Vulkan loader and Mesa's lavapipe (mesa-vulkan-drivers)")
    code = (Path(root) / "src/vklayer-steamvr/test_ctrls_gpu.c").read_text(encoding="utf-8")
    exe = build_native(code, lang="c", flags=[*headers, loader[0], "-pthread", "-ldl", "-lm"])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=120,
                       env=dict(os.environ, VK_DRIVER_FILES=icd[0], VK_ICD_FILENAMES=icd[0], LP_NUM_THREADS="2"))
    if r.returncode == 77:
        pytest.skip("no Vulkan device, or a headset's own files in /dev/shm")
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


def test_the_frames_submission(build_native, headers):
    exe = build_native(FRAME, lang="c", flags=[*headers, "-pthread", "-ldl", "-lm"])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=20, env=dict(os.environ, QUEST1_DIRECT_SCANOUT="1"))
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


def test_the_play_areas_walls(build_native, headers):
    """SteamVR's walls go from vrcompositor's eye to the app's or the stream's picture, and back to vrcompositor whenever something is not as known."""
    exe = build_native(FRAME.split("int main(void)")[0] + WALLS, lang="c", flags=[*headers, "-pthread", "-ldl", "-lm"])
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


WALLS = r"""
static unsigned drawn;
static struct q1w_push pushed[256];
static void draw_indexed(VkCommandBuffer cb, uint32_t n, uint32_t ic, uint32_t fi, int32_t vo, uint32_t fin)
{
    assert(n == 60 && ic == 1);
    drawn++;
}
static void push(VkCommandBuffer cb, VkPipelineLayout pl, VkShaderStageFlags st, uint32_t off, uint32_t size, const void *v)
{
    if (size == sizeof(struct q1w_push))
        memcpy(&pushed[drawn], v, size);
}
static PFN_vkVoidFunction some(VkDevice d, const char *name)
{
    return !strcmp(name, "vkCmdDrawIndexed") ? (PFN_vkVoidFunction)draw_indexed : !strcmp(name, "vkCmdPushConstants") ? (PFN_vkVoidFunction)push :
           (PFN_vkVoidFunction)nothing;
}
static void turned(const float *m, float r[16])
{
    for (int i = 0; i < 16; i++)
        r[i] = m[4 * (i % 4) + i / 4];
}
//! An eye at x, 1.6, 0 looking to `yaw`: to the room (`pose`) and from it (`view`), row-major, for column vectors
static void eye_at(float x, float yaw, float pose[16], float view[16])
{
    const float c = cosf(yaw), s = sinf(yaw);
    const float p[16] = {c, 0, s, x, 0, 1, 0, 1.6f, -s, 0, c, 0, 0, 0, 0, 1};
    const float v[16] = {c, 0, -s, -c * x, 0, 1, 0, -1.6f, s, 0, c, -s * x, 0, 0, 0, 1};
    memcpy(pose, p, sizeof(p));
    memcpy(view, v, sizeof(v));
}

enum { MESHES = 45 };
static VkCommandBuffer cb;
static VkQueue queue;
static struct device *dv;
static const VkBuffer ub = (VkBuffer)0x7000;
static float P[16] = {1, 0, .1f, 0, 0, .9f, -.05f, 0, 0, 0, -1, -.1f, 0, 0, -1, 0}, APP[16] = {.8f, 0, 0, 0, 0, .85f, 0, 0, 0, 0, -1, -.1f, 0, 0, -1, 0};
static float u[2][156];
static unsigned out; //!< meshes left out of vrcompositor's eyes, in the frame recorded last
static bool linked; //!< the frames are a stream's

//! A frame of vrcompositor's with the walls, up to its submit. `head`: where it looks; the app's picture is a little older
static void record(float head)
{
    memset(L + 16, 0, 928);
    picture(0, 7, 1);
    put(0, 0);
    rm_cb_begin(dv, cb);
    qs_scene_cb_begin(cb);
    qw_cb_begin(cb);
    const VkDescriptorSet set = (VkDescriptorSet)0x4000;
    const VkDescriptorBufferInfo bi = {ub, 0, 624};
    const VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &bi},
                                       {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 4, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &bi}};
    rm_note_writes(2, w, 0, NULL);
    rm_bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, VK_NULL_HANDLE, 0, 1, &set, 0);
    out = 0;
    for (int h = 0; h < 2; h++) {
        float pose[16], view[16], m[16];
        eye_at(h ? .03f : -.03f, head, pose, view);
        memset(u[h], 0, sizeof(u[h]));
        u[h][0] = u[h][5] = u[h][10] = u[h][15] = 1;
        memcpy(u[h] + 16, view, sizeof(view));
        memcpy(u[h] + 32, P, sizeof(P));
        u[h][99] = u[h][106] = u[h][107] = 1;
        turned(pose, B[h]);
        const float inv[16] = {1 / P[0], 0, 0, P[2] / P[0], 0, 1 / P[5], 0, P[6] / P[5], 0, 0, 0, -1, 0, 0, 1 / P[11], P[10] / P[11]};
        turned(inv, B[h] + 64);
        B[h][98] = 1 - .1f / 1000; // (a kilometre away)
        eye_at(h ? .03f : -.03f, head - .02f, pose, view);
        turned(APP, m);
        memcpy(L + 16 + 32 + h * 448, m, sizeof(m));
        turned(view, m);
        memcpy(L + 16 + 32 + h * 448 + 256, m, sizeof(m));
        pthread_mutex_lock(&qs_cbst_lock);
        typeof(qs_cbst[0]) *e = qs_cbst_get(cb, true);
        e->in_run = e->redirect = e->compose = true;
        e->own = !linked;
        e->eye = h;
        e->walls = Q1W_LINES;
        pthread_mutex_unlock(&qs_cbst_lock);
        for (int i = 0; i < MESHES; i++) {
            u[h][3] = (float)i; // (each mesh in its place)
            rm_update(cb, ub, 0, 624, u[h]);
            const VkBuffer vb = (VkBuffer)(uintptr_t)(0xa000 + 16 * i);
            const VkDeviceSize zero = 0;
            pthread_mutex_lock(&qs_cbst_lock);
            qs_cbst_get(cb, true)->vb = (uint64_t)vb;
            qs_cbst_get(cb, true)->vb_off = zero;
            pthread_mutex_unlock(&qs_cbst_lock);
            qw_index(cb, (VkBuffer)(uintptr_t)(0xb000 + 16 * i), 0, VK_INDEX_TYPE_UINT16);
            out += qw_draw(cb, 60, 1, 0, 0, 0);
        }
    }
}
static void submitted(void)
{
    const VkSubmitInfo s = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    static int idx;
    drawn = 0;
    frame(cb, idx++ % 4);
    assert(QueueSubmit(queue, 1, &s, VK_NULL_HANDLE) == VK_SUCCESS);
    drain(dv);
    memset(runs, 0, sizeof(runs));
    atomic_store(&calls, 0);
    assert(!atomic_load(&qw_noted));
}
static void again(void) { qw.room.hold_ns = 0; }

static uint32_t baked; //!< the key colour that a new picture's copy took out of it
//! A stream's frame, up to its end: with a new picture in it or not, keyed or not. How many meshes were drawn over the picture
static unsigned streamed(float head, bool fresh, uint32_t key, int *shown)
{
    static int idx;
    const int i = idx++ % 4;
    qmc_reserved(i);
    record(head);
    if (fresh) {
        VkFramebuffer fb;
        const int s = qmc_take(&fb, qmc.w, qmc.h);
        assert(s >= 0);
        qmc_copied(cb, s, baked);
    }
    for (int e = 0; e < 2; e++) { // the wide views of the PC's atlas
        float bd[16] = {0};
        bd[1] = 0, bd[5] = .25f + .5f * e, bd[9] = 1, bd[13] = .5f + .5f * e;
        bd[10] = .5f, bd[14] = .125f;
        memcpy(L + 16 + 32 + e * 448 + 384, bd, sizeof(bd));
    }
    put(16 + 12, key);
    drawn = 0;
    frame(cb, i);
    pthread_mutex_lock(&qmc.lock);
    qmc.cap[0].app = qmc.cap[0].empty = false;
    qmc.cap[0].buf = qmc.latest;
    qmc.img_buf[i] = qmc.latest;
    pthread_mutex_unlock(&qmc.lock);
    const VkSubmitInfo s = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    assert(QueueSubmit(queue, 1, &s, VK_NULL_HANDLE) == VK_SUCCESS);
    drain(dv);
    assert(runs[0] == (drawn ? 2 : 1)); // (after vrcompositor's commands, or nothing at all)
    memset(runs, 0, sizeof(runs));
    atomic_store(&calls, 0);
    assert(!atomic_load(&qw_noted) && qmc.params[i].buf == qmc.latest);
    *shown = qmc.params[i].buf;
    return drawn;
}

static int streams(void)
{
    linked = true;
    memset(&qw.room, 0, sizeof(qw.room));
    qmc.w = 1024, qmc.h = 4096;
    for (int i = 0; i < 4; i++)
        qmc.b[i].srgb_fb = (VkFramebuffer)(uintptr_t)(i + 11);
    struct q1_views v = {.eyes = 2};
    for (int e = 0; e < 2; e++) {
        const float wide[4] = {0, .25f + .5f * e, 1, .5f + .5f * e}, inset[4] = {.3f, .32f + .5f * e, .7f, .42f + .5f * e};
        memcpy(v.wide[e], wide, sizeof(wide));
        memcpy(v.inset[e], inset, sizeof(inset));
    }
    qcp_set_picture_views(&v);
    F[0][57] = F[1][57] = 1; // (sRGB values)
    int a, b;
    // vrcompositor's until the way is known, whatever is new; then a picture gets them that is shown with vrcompositor's still
    unsigned n = 0;
    memset(qw.view_ns, 0, sizeof(qw.view_ns));
    for (int i = 0; i < Q1W_LEARN; i++) {
        n += streamed(.3f, i % 2, 0, &a);
        assert(out == 0);
    }
    assert(n == 0);
    assert(streamed(.3f, true, 0, &a) == 4 * MESHES && out == 0);
    // from then on none in the eyes: a new picture gets its own, in the wide views and in the insets, one shown again has them
    for (int i = 0; i < 12; i++) {
        const bool fresh = i % 3 == 2;
        assert(streamed(.3f + .1f * i, fresh, 0, &b) == (fresh ? 4 * MESHES : 0));
        assert(out == 2 * MESHES && (a != b) == fresh && !qw.room.bad);
        a = b;
    }
    // the wide view's and the inset's own places for the same point: the inset shows that part of the wide view, larger
    for (int h = 0; h < 2; h++) {
        const struct q1w_push *w = &pushed[2 * h * MESHES], *s = &pushed[(2 * h + 1) * MESHES];
        const float d[3] = {.3f, -.2f, -1};
        float x[2][3];
        for (int i = 0; i < 3; i++) {
            x[0][i] = w->at[3 * i] * d[0] + w->at[3 * i + 1] * d[1] + w->at[3 * i + 2] * d[2];
            x[1][i] = s->at[3 * i] * d[0] + s->at[3 * i + 1] * d[1] + s->at[3 * i + 2] * d[2];
        }
        const float u = .5f + .5f * x[0][0] / x[0][2], t = .25f + .25f * (.5f + .5f * x[0][1] / x[0][2]);
        assert(fabsf((u - .3f) / .4f - (.5f + .5f * x[1][0] / x[1][2])) < 1e-3f && fabsf((t - .32f) / .1f - (.5f + .5f * x[1][1] / x[1][2])) < 1e-3f);
        assert(!memcmp(w->model, s->model, sizeof(w->model)) && s->px > 1.5f * w->px);
    }
    // the stream waits: vrcompositor draws them where they are now, over the old picture, until a new one has them
    qmc.b[qmc.latest].walls_ns -= Q1W_OLD_NS;
    assert(streamed(.3f, false, 0, &a) == 0 && out == 0);
    assert(streamed(.3f, true, 0, &a) == 4 * MESHES && out == 0);
    assert(streamed(.3f, true, 0, &a) == 4 * MESHES && out == 2 * MESHES);
    // a picture without them (they were not shown then): the same
    qmc.b[qmc.latest].walls_ns = 0;
    assert(streamed(.3f, false, 0, &a) == 0 && out == 0);
    assert(streamed(.3f, true, 0, &a) == 4 * MESHES && out == 0);
    // the PC keys it: nothing over it. The one frame that did not know goes without, then they are vrcompositor's
    assert(streamed(.3f, true, 2, &a) == 0 && out == 2 * MESHES);
    for (int i = 0; i < 5; i++)
        assert(streamed(.3f, i % 2, 2, &a) == 0 && out == 0);
    again();
    for (int i = 0; i < 5; i++)
        assert(streamed(.3f, i % 2, 2, &a) == 0 && out == 0);
    // its copy takes the key out: over it again, from the frame after the first such picture
    baked = 2;
    assert(streamed(.3f, true, 2, &a) == 4 * MESHES && out == 0 && qmc_baked(a));
    for (int i = 0; i < 6; i++)
        assert(streamed(.3f, i % 2, 2, &a) == (i % 2 ? 4 * MESHES : 0) && out == 2 * MESHES);
    // no longer keyed
    baked = 0;
    assert(streamed(.3f, true, 0, &a) == 4 * MESHES && out == 2 * MESHES && !qmc_baked(a));
    // an app's picture has none of a stream's
    for (int i = 0; i < 2 * Q1W_LEARN; i++)
        streamed(.3f, true, 0, &a);
    assert(out == 2 * MESHES && qmc_walls_carried());
    qmc.of_app = true;
    assert(!qmc_walls_carried());
    qmc.of_app = false;
    // a buffer without its sRGB view
    for (int i = 0; i < 4; i++)
        qmc.b[i].srgb_fb = VK_NULL_HANDLE;
    assert(streamed(.3f, true, 0, &a) == 0 && streamed(.3f, true, 0, &a) == 0 && out == 0);
    // the first picture of another size has none of the buffers
    VkFramebuffer fb;
    for (int i = 0; i < 4; i++)
        qmc_reserved(i);
    assert(qmc_take(&fb, qmc.w - 64, qmc.h) < 0 && qmc_take(&fb, qmc.w, qmc.h) >= 0);
    // the pictures no longer go by themselves (quest1_live.c): a frame recorded before has Monado's last one, none if that Monado has none
    static struct qd_swapchain sc = {.mon_sock = 3};
    struct q1d_stream o;
    qmc.sent_sock = 4, qmc.sent = qmc.n, qmc.want_ns = now_ns();
    qmc.params[1].buf = 2, qmc.params[1].live = 1;
    qmc.pictured = true;
    assert(!ql_live());
    qmc_frame_locked(&sc, 1, &o);
    assert(o.buf == 2 && o.live);
    qmc_mon_connected();
    qmc.sent_sock = 4, qmc.sent = qmc.n;
    qmc_frame_locked(&sc, 1, &o);
    assert(o.buf == -1);
    return 0;
}

static uint8_t kind_of(uint64_t vs, uint64_t fs, VkBlendFactor src, uint32_t stride)
{
    static const char *const names[2] = {"a_vs.spv", "a_ps.spv"};
    room_nfiles = 2;
    for (int i = 0; i < 2; i++)
        snprintf(room_files[i].name, sizeof(room_files[i].name), "%s", names[i]);
    room_files[0].size = Q1W_VS_SIZE, room_files[0].fnv = vs;
    room_files[1].size = fs == Q1W_SQUARES_FNV ? Q1W_SQUARES_SIZE : Q1W_LINES_SIZE, room_files[1].fnv = fs;
    room_modules[0].m = (VkShaderModule)1, room_modules[0].name = room_files[0].name;
    room_modules[1].m = (VkShaderModule)2, room_modules[1].name = room_files[1].name;
    const VkPipelineShaderStageCreateInfo st[2] = {{.stage = VK_SHADER_STAGE_VERTEX_BIT, .module = (VkShaderModule)1},
                                                   {.stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = (VkShaderModule)2}};
    const VkVertexInputBindingDescription b = {0, stride, VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription a[2] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 12}};
    const VkPipelineVertexInputStateCreateInfo vi = {.vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &b,
                                                     .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = a};
    const VkPipelineInputAssemblyStateCreateInfo ia = {.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkPipelineRasterizationStateCreateInfo rs = {.cullMode = VK_CULL_MODE_NONE};
    const VkPipelineColorBlendAttachmentState ba = {VK_TRUE, src, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE,
                                                    VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 0xf};
    const VkPipelineColorBlendStateCreateInfo bs = {.attachmentCount = 1, .pAttachments = &ba};
    const VkGraphicsPipelineCreateInfo gp = {.stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
                                             .pRasterizationState = &rs, .pColorBlendState = &bs};
    qd_named_note(&gp, (VkPipeline)0x640);
    return qd_pipeline_walls((VkPipeline)0x640);
}

int main(void)
{
    // SteamVR's two shaders by their code, in the state they are known in, and nothing else
    const VkBlendFactor one = VK_BLEND_FACTOR_ONE;
    assert(kind_of(Q1W_VS_FNV, Q1W_LINES_FNV, one, 20) == Q1W_LINES && kind_of(Q1W_VS_FNV, Q1W_SQUARES_FNV, one, 20) == Q1W_SQUARES);
    assert(!kind_of(Q1W_VS_FNV + 1, Q1W_LINES_FNV, one, 20) && !kind_of(Q1W_VS_FNV, Q1W_LINES_FNV + 1, one, 20));
    assert(!kind_of(Q1W_VS_FNV, Q1W_LINES_FNV, VK_BLEND_FACTOR_SRC_ALPHA, 20) && !kind_of(Q1W_VS_FNV, Q1W_LINES_FNV, one, 32));

    struct device *d = dv = calloc(1, sizeof(*d));
    assert(q1_reg_add(&g_devices, d) == 0);
    d->gdpa = some;
    d->QueueSubmit = submit;
    d->MapMemory = map;
    pthread_mutex_init(&d->mutex, NULL);
    pthread_mutex_init(&d->queue_mutex, NULL);
    pthread_cond_init(&d->cond, NULL);
    struct { void *key; } q = {d->key}, c1 = {d->key};
    cb = (VkCommandBuffer)&c1;
    queue = (VkQueue)&q;
    pthread_create(&d->worker, NULL, worker_main, d);
    pthread_create(&d->completer, NULL, completer_main, d);
    qs_scene_w = 1500, qs_scene_h = 1664;
    atomic_store(&qmc_219, 1);
    qap.tried = qap.ok = qwd.tried = qwd.ok = true;
    qap.device = d->handle;
    for (int i = 0; i < QAP_FRAMES; i++)
        qap.cb[i] = (VkCommandBuffer)(uintptr_t)(100 + i);
    uint32_t buf[2];
    q1_app_size(1000, 1200, 1500, 1664, qap.eye, buf);
    qmc.w = buf[0], qmc.h = buf[1], qmc.n = 4, qmc.of_app = true;
    for (int i = 0; i < 4; i++) {
        qmc.b[i].fb = (VkFramebuffer)(uintptr_t)(i + 1);
        qmc.b[i].srgb_fb = (VkFramebuffer)(uintptr_t)(i + 11);
    }
    for (int h = 0; h < 2; h++) {
        uint32_t e = h, own = 0, its = 7;
        memcpy(&F[h][72], &e, 4);
        F[h][48] = F[h][49] = F[h][50] = F[h][52] = F[h][53] = F[h][54] = 1;
        memcpy(&B[h][96], &own, 4);
        memcpy(&B[h][97], &its, 4);
    }
    VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .extent = {1000, 1200, 1}};
    VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .viewType = VK_IMAGE_VIEW_TYPE_2D, .image = (VkImage)0x200000};
    qap_note_image(vc.image, &ic);
    VkDescriptorImageInfo ii[3];
    for (int k = 0; k < 3; k++) {
        ii[k] = (VkDescriptorImageInfo){VK_NULL_HANDLE, (VkImageView)(uintptr_t)(16 * (k + 1)), VK_IMAGE_LAYOUT_GENERAL};
        qap_note_view(ii[k].imageView, &vc);
    }
    make_set(sets[0], 7, false, ii);
    make_set(sets[1], 7, false, ii);
    make_set((VkDescriptorSet)0x4000, 1, false, ii);
    const VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 624,
                                   .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    rm_note_buffer(ub, &bc);

    // vrcompositor's own in the first frames, looked at; then none in its eyes, all over the picture
    for (int i = 0; i < Q1W_LEARN + 1; i++) { // (the first one only says where the head is)
        record(.3f);
        assert(out == 0);
        submitted();
        assert(drawn == 0);
    }
    for (int i = 0; i < 20; i++) {
        record(.3f + .1f * (float)i); // (the head turns)
        assert(out == 2 * MESHES);
        submitted();
        assert(drawn == 2 * MESHES);
    }
    // where the distortion pass puts what vrcompositor drew there, for what is far away
    const struct q1d_stream *st = &qmc.params[(Q1W_LEARN + 20) % 4];
    assert(st->buf >= 0);
    for (int h = 0; h < 2; h++) {
        const float yaw = .3f + 1.9f, far[3] = {-900 * sinf(yaw - .1f), 1.6f + 90, -900 * cosf(yaw - .1f)}; // (a point of the first mesh)
        const float *V = u[h] + 16, *H = st->half[h].h;
        float e[3], c[3], t[3], r[3];
        for (int i = 0; i < 3; i++)
            e[i] = V[4 * i] * far[0] + V[4 * i + 1] * far[1] + V[4 * i + 2] * far[2] + V[4 * i + 3];
        const float x = (P[0] * e[0] + P[2] * e[2]) / -e[2], y = (P[5] * e[1] + P[6] * e[2]) / -e[2];
        assert(fabsf(x) < 1 && fabsf(y) < 1);
        for (int i = 0; i < 3; i++)
            c[i] = x * H[i] + y * H[3 + i] + H[6 + i];
        const float *uv = st->half[h].uv, tu = uv[0] + (.5f + .5f * c[0] / c[2]) * (uv[2] - uv[0]), tv = uv[1] + (.5f - .5f * c[1] / c[2]) * (uv[3] - uv[1]);
        const struct q1w_push *p = &pushed[h * MESHES];
        for (int i = 0; i < 3; i++)
            t[i] = p->model[4 * i] * far[0] + p->model[4 * i + 1] * far[1] + p->model[4 * i + 2] * far[2] + p->model[4 * i + 3];
        for (int i = 0; i < 3; i++)
            r[i] = p->at[3 * i] * t[0] + p->at[3 * i + 1] * t[1] + p->at[3 * i + 2] * t[2];
        const float px = (.5f + .5f * r[0] / r[2]) * 1000, top = (float)(h * (1200 + 2 * Q1_APP_EDGE)), py = top + (.5f + .5f * r[1] / r[2]) * (1200 + 2 * Q1_APP_EDGE);
        if (!(fabsf(px - tu * 1000) < .5f && fabsf(py - tv * qmc.h) < .5f)) {
            printf("eye %d: %.1f %.1f, not %.1f %.1f\n", h, px, py, tu * 1000, tv * qmc.h);
            return 1;
        }
    }

    // a mesh written again in the frame it was drawn in: nothing of it is drawn, and vrcompositor has them for a while
    record(.3f);
    assert(out == 2 * MESHES);
    qw_written(cb, (VkBuffer)0x9000);
    qw_written(cb, (VkBuffer)(uintptr_t)(0xb000 + 16 * 3));
    submitted();
    assert(drawn == 0);
    record(.3f);
    assert(out == 0);
    submitted();
    again();
    record(.3f);
    assert(out == 2 * MESHES);
    submitted();
    assert(drawn == 2 * MESHES);

    // no view of the picture in this frame: the last one is shown, walls and all, and the next frames are vrcompositor's
    record(.3f);
    assert(out == 2 * MESHES);
    memset(L + 16, 0, 928);
    put(16 + 8, 7);
    submitted();
    assert(drawn == 0);
    record(.3f);
    assert(out == 0);
    submitted();
    again();

    // a frame that vrcompositor composites itself, more meshes than there is room for
    record(.3f);
    qs_cbst_get(cb, true)->compose = false;
    assert(!qw_draw(cb, 60, 1, 0, 0, 0));
    qs_cbst_get(cb, true)->compose = true;
    assert(!qw_draw(cb, 60, 2, 0, 0, 0)); // (instances)
    for (int i = MESHES; i < Q1W_DRAWS; i++)
        assert(qw_draw(cb, 60, 1, 0, 0, 0));
    assert(!qw_draw(cb, 60, 1, 0, 0, 0));
    submitted();
    // uniforms that the layer did not see
    record(.3f);
    rm_buf_unknown(ub, 64, 4);
    assert(!qw_draw(cb, 60, 1, 0, 0, 0));
    submitted();
    assert(drawn == 2 * MESHES);
    // recorded and never submitted: nothing stays
    record(.3f);
    qw_cb_begin(cb);
    assert(!atomic_load(&qw_noted));
    // a buffer without its sRGB view
    qmc.b[0].srgb_fb = qmc.b[1].srgb_fb = qmc.b[2].srgb_fb = qmc.b[3].srgb_fb = VK_NULL_HANDLE;
    record(.3f);
    submitted();
    assert(drawn == 0);
    record(.3f);
    assert(out == 0);
    qw_cb_begin(cb);
    assert(streams() == 0);
    printf("ok\n");
    return 0;
}
"""
