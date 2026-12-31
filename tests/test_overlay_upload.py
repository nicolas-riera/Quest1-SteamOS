"""src/q1desktop/q1gfx.h: the wait for an upload of the 2D windows."""
import re
import subprocess
from pathlib import Path


def test_a_slow_gpu_does_not_end_the_windows(root, build_native):
    """With the memory full an upload was seen to take 2 s: the program ended after one, all the windows with it."""
    src = (Path(root) / "src/q1desktop/q1gfx.h").read_text(encoding="utf-8")
    wait = src[src.index("static VkResult fence_wait("):]
    exe = build_native("""
#include <cstdint>
#include <cstdio>
enum VkResult { VK_SUCCESS, VK_TIMEOUT = 2, VK_ERROR_DEVICE_LOST = -4 };
typedef int VkDevice, VkFence;
#define VK_TRUE 1
static const char *g_prog = "test";
static int left;
static VkResult end;
static VkResult vkWaitForFences(VkDevice, uint32_t, const VkFence *, int, uint64_t) { return left-- > 0 ? VK_TIMEOUT : end; }
%s
int main()
{
	left = 2;
	if (fence_wait(0, 0) != VK_SUCCESS || left != -1)
		return 1;
	left = 1, end = VK_ERROR_DEVICE_LOST; // a GPU that is gone is still an error
	return fence_wait(0, 0) == VK_ERROR_DEVICE_LOST ? 0 : 2;
}
""" % wait[:wait.index("\n}\n") + 3], lang="c++")
    assert subprocess.run([exe]).returncode == 0
    assert src.count("vkWaitForFences(") == 1, "each wait goes through it"


def test_what_changes_all_the_time_is_one_image(root):
    """SteamVR keeps every picture that it is given by file or as raw memory: the performance overlay's were 2 GB in an hour."""
    src = Path(root) / "src"
    hud = (src / "q1perfhud/q1perfhud.cpp").read_text(encoding="utf-8")
    assert "SetOverlayTexture(ov" in hud and not re.search(r"SetOverlay(Raw|FromFile)\(", hud)
    # elsewhere only for an icon: q1desktop's own, q1apps' of a window
    given = {p.name: len(re.findall(r"SetOverlay(?:Raw|FromFile)\(", p.read_text(encoding="utf-8"))) for p in src.rglob("*.cpp")}
    assert {n: c for n, c in given.items() if c} == {"q1desktop.cpp": 1, "q1apps.cpp": 2}
