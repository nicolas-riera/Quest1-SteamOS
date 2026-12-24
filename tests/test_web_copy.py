"""The pages of SteamVR's web helper, copied by the layer in pieces and only where they changed (src/vklayer-steamvr/quest1_webcopy.c): the whole
layer on a PC's software driver, under a program that copies as the web helper does and reads each texture back."""
import glob
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

LAYER = "src/vklayer-steamvr"


def includes():
    sdk = Path(os.environ.get("Q1_SDK_DIR", "")) / "Vulkan-Headers" / "include"
    if not sys.platform.startswith("linux") or not (sdk / "vulkan/vulkan.h").exists():
        pytest.skip("needs Linux and Q1_SDK_DIR with the public Vulkan headers")
    mdp = Path(ROOT) / "src/monado/src/xrt/compositor/main"
    return ["-I%s" % d for d in (sdk, Path(ROOT) / LAYER, mdp, mdp / "msm")]


@pytest.fixture(scope="module")
def built(tmp_path_factory):
    """(the folder with the layer, its manifest and the program under the web helper's name and another, the environment with it, and without)"""
    inc = includes()
    icd = sorted(glob.glob("/usr/share/vulkan/icd.d/lvp_icd*.json"))
    loader = sorted(glob.glob("/usr/lib/*/libvulkan.so.1"))
    if not icd or not loader:
        pytest.skip("needs a Vulkan loader and Mesa's lavapipe (mesa-vulkan-drivers)")
    at = tmp_path_factory.mktemp("webcopy")
    src = Path(ROOT) / LAYER
    so = at / "layer.so"
    for args in (["-fPIC", "-shared", "-fvisibility=hidden", "-w", "-o", so, src / "quest1_compat.c", "-lpthread", "-lm", "-ldl"],
                 ["-o", at / "vrwebhelper", src / "test_webcopy_gpu.c", loader[0]]):
        r = subprocess.run(["gcc", "-std=gnu11", "-O2", *inc, *map(str, args)], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr[-3000:]
    os.link(at / "vrwebhelper", at / "another")
    manifest = json.loads((src / "VkLayer_quest1_steamvr_compat.json").read_text(encoding="utf-8"))
    manifest["layer"]["library_path"] = str(so)
    (at / "layer.json").write_text(json.dumps(manifest), encoding="utf-8")
    env = dict(os.environ, VK_DRIVER_FILES=icd[0], VK_ICD_FILENAMES=icd[0], LP_NUM_THREADS="2", HOME=str(at))
    return at, dict(env, VK_LAYER_PATH=str(at), VK_INSTANCE_LAYERS=manifest["layer"]["name"], QUEST1_STEAMVR_COMPAT="1"), env


def run(at, env, name, *args):
    r = subprocess.run([str(at / name), *args], capture_output=True, text=True, timeout=120, env=env)
    if r.returncode == 77:
        pytest.skip("no Vulkan device")
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]
    return r.stderr


@pytest.mark.parametrize("forget", [[], ["forget"]])
def test_the_picture_is_the_same_and_less_is_copied(built, forget):
    at, env, plain = built
    assert "web page" not in run(at, plain, "vrwebhelper", "60", *forget)
    said = re.findall(r"web page: (\d+) copies in [\d.]+ s, (\d+) pieces, ([\d.]+)% of the pixels", run(at, env, "vrwebhelper", "60", *forget))
    assert sum(int(c) for c, _, _ in said) == 60  # every copy was the layer's
    assert sum(int(n) for _, n, _ in said) > 60  # in pieces
    assert all(0 < float(p) < 50 for _, _, p in said)  # and not the whole page each time


def test_another_program_keeps_its_copies(built):
    at, env, _ = built
    assert "web page" not in run(at, env, "another", "6")


def test_what_a_submission_signals_comes_after_the_last_piece(build_native):
    exe = build_native(SUBMISSION, lang="c", flags=[*includes(), "-w", "-pthread", "-ldl", "-lm"])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=20)
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


SUBMISSION = r"""
#include "quest1_compat.c"
#include <assert.h>

#define H(type, n) ((type)(uintptr_t)(n))
int main(void)
{
    program_invocation_short_name = "vrwebhelper";
    const VkQueue queue = H(VkQueue, 1);
    const VkCommandBuffer cb = H(VkCommandBuffer, 0x10);
    const VkSemaphore waits[1] = {H(VkSemaphore, 0x20)}, signals[2] = {H(VkSemaphore, 0x21), H(VkSemaphore, 0x22)};
    const VkPipelineStageFlags stage[1] = {VK_PIPELINE_STAGE_TRANSFER_BIT};
    const VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 1, waits, stage, 1, &cb, 2, signals};
    for (uint32_t more = 0; more < 4; more++) { // pieces after the first
        struct qwc_picture *p = &qwc.pic[1];
        *p = (struct qwc_picture){.state = 1, .cb = cb, .n = more, .fence = H(VkFence, 0x40)};
        for (uint32_t i = 0; i < more; i++)
            p->own[i] = H(VkCommandBuffer, 0x100 + i);
        struct submit_job *first = job_build(queue, 1, &si), *last = first;
        last->app_fence = H(VkFence, 0x30);
        assert(qwc_submit(queue, &last, 1, &si) == more + 1);
        struct submit_job *j = first;
        for (uint32_t i = 0; i <= more; i++, j = j->next) {
            const VkSubmitInfo *s = &j->batches[0].info;
            assert(j->nbatches == 1 && s->commandBufferCount == 1 && s->pCommandBuffers[0] == (i ? p->own[i - 1] : cb));
            assert(s->waitSemaphoreCount == !i && (i || s->pWaitSemaphores[0] == waits[0]));
            assert(s->signalSemaphoreCount == (i == more ? 2 : 0) && j->app_fence == (i == more ? H(VkFence, 0x30) : VK_NULL_HANDLE));
            assert(i != more || (s->pSignalSemaphores[0] == signals[0] && s->pSignalSemaphores[1] == signals[1]));
        }
        assert(j == last && !j->next && !j->nbatches && j->app_fence == p->fence && p->state == 2); // then the layer's own fence
        while (first) {
            struct submit_job *next = first->next;
            job_free(first);
            first = next;
        }
    }
    // nothing of ours in it: as it came
    struct submit_job *only = job_build(queue, 1, &si), *last = only;
    last->app_fence = H(VkFence, 0x30);
    assert(!qwc_submit(queue, &last, 1, &si) && last == only && !only->next && only->app_fence == H(VkFence, 0x30));
    assert(only->batches[0].info.signalSemaphoreCount == 2);
    return 0;
}
"""
