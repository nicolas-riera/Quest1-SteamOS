"""The tables of the SteamVR layer after days: what is destroyed gives its place back, what lives keeps its own; and what could not be made
once, with the memory short, is asked for again (docs/performance.md, 2026-12-24)."""
import re
import subprocess
from pathlib import Path


def cut(s, a, b):
    i = s.index(a)
    return s[i:s.index(b, i)]


C = r"""
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint64_t VkImageView, VkImage;
typedef struct { VkImage image; int format; struct { uint32_t baseMipLevel; } subresourceRange; } VkImageViewCreateInfo;
typedef struct { struct { uint32_t width, height; } extent; } VkImageCreateInfo;
static int qs_scene_w = 1;
#define QPG_VIEWS 128
struct qpg_img { uint64_t img; struct { uint32_t format; } tex; };
static struct { pthread_mutex_t lock; struct { uint64_t view, img; } view[QPG_VIEWS]; unsigned next_view; } qpg = {PTHREAD_MUTEX_INITIALIZER};
static struct qpg_img *qpg_find(uint64_t i) { static struct qpg_img e; e.img = i; return &e; }
@VIEWS@
static pthread_mutex_t qs_scene_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t image; uint32_t w, h; } qs_scene_imgs[32];
static unsigned qs_nscene;
static void note(VkImage image, const VkImageCreateInfo *ci)
{
@NOTE@
}
@EYES@
static struct { struct { uint64_t dst; char more[32]; } copy[16]; unsigned ncopy; } qmc;
static void copied(uint64_t dst)
{
@COPY@
}
static bool copy_known(uint64_t dst)
{
	int n = 0;
	for (unsigned k = 0; k < qmc.ncopy; k++)
		n += qmc.copy[k].dst == dst;
	return n == 1;
}
#define NEED(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void)
{
	// one page stays open while 1000 others come and go, 20 at a time
	VkImageViewCreateInfo ci = {.image = 7};
	qpg_note_view(42, &ci);
	VkImageCreateInfo eye = {{1440, 1600}}, other = {{1024, 512}};
	note(9, &eye);
	uint32_t h;
	for (uint64_t i = 1000; i < 2000; i++) {
		ci.image = i;
		qpg_note_view(i, &ci);
		note(i, &other);
		if (i >= 1020) {
			qpg_forget_view(i - 20);
			qs_scene_forget(i - 20);
			NEED(!qs_scene_img_size(i - 20, &h));
		}
		bool there = false;
		for (int k = 0; k < QPG_VIEWS; k++)
			there |= qpg.view[k].view == 42 && qpg.view[k].img == 7;
		NEED(there);
		NEED(qs_scene_img_size(9, &h) == 1440 && h == 1600 && qs_scene_img_size(i, &h) == 1024);
	}
	NEED(!qs_scene_img_size(0, &h));
	// two buffers copied to at each frame, and a new one with each: all are found at the draw
	for (uint64_t i = 100; i < 200; i++) {
		copied(1);
		copied(i);
		copied(2);
		NEED(copy_known(1) && copy_known(2) && copy_known(i) && qmc.ncopy <= 16);
	}
	return 0;
}
"""


def test_the_page_the_eyes_and_the_copies_stay_known(root, build_native):
    def src(n):
        return (Path(root) / "src/vklayer-steamvr" / n).read_text(encoding="utf-8")
    eyes = src("quest1_scanout.c")
    code = C
    for name, part in (("VIEWS", cut(src("quest1_pagecut.c"), "//! vkDestroyImageView", "//! vkUpdateDescriptorSets")),
                       ("NOTE", cut(eyes, "	pthread_mutex_lock(&qs_scene_lock);\n	unsigned k = 0; // a free place", "}\n\n")),
                       ("EYES", cut(eyes, "//! vkDestroyImage\nstatic void qs_scene_forget", "	return 0;\n}") + "	return 0;\n}"),
                       ("COPY", cut(src("quest1_compose.c"), "	unsigned k = 0;\n	while (k < qmc.ncopy && qmc.copy[k].dst != dst)",
                                    "	qmc.copy[k].smem"))):
        code = code.replace("@%s@" % name, part)
    r = subprocess.run([build_native(code, lang="c", flags=["-pthread"])], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
    assert "qpg_forget_view(view)" in cut(src("quest1_scanout_twins.c"), "qs_DestroyImageView(VkDevice", "\n}")
    assert "qs_scene_forget(image)" in cut(src("quest1_modifier_extfmt.c"), "DestroyImage(VkDevice", "\n}")


def test_what_failed_once_is_asked_for_again(root):
    """No latch: a time, and the part that was made goes."""
    layer, monado = Path(root) / "src/vklayer-steamvr", Path(root) / "src/monado/src/xrt/compositor/main"
    for f in (layer / "quest1_hud.c", layer / "quest1_backdrop.c", monado / "comp_window_mdp_warp.c", monado / "comp_window_mdp_spect.c"):
        s = f.read_text(encoding="utf-8")
        assert not re.search(r"(hud_|qbd\.|vk\.|V->|S->)failed\b", s), f.name
        assert re.search(r"failed_ns [<>] (MDP|QH)_AGAIN_NS", s), f.name
    warp = (monado / "comp_window_mdp_warp.c").read_text(encoding="utf-8")
    init = cut(warp, "\nwarp_init(struct mdp_target *t)", "\n}")
    assert init.index("warp_make(t)") < init.index("warp_unmake(t)") < init.rindex("failed_ns =")
    tick = (monado / "comp_window_mdp_tick.c").read_text(encoding="utf-8")
    assert "commit_raw && !D->lens && direct_commit(" in tick, "the eyes as rendered are never shown as they are"


SETS = r"""
#include <pthread.h>
#include <stdio.h>
#include "%s/src/vklayer-steamvr/quest1_appcopy.h"
typedef uint64_t VkDescriptorSet, VkImageView;
enum { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE = 2 };
typedef struct { VkImageView imageView; } VkDescriptorImageInfo;
typedef struct { VkDescriptorSet dstSet; uint32_t dstBinding, descriptorCount, descriptorType; const VkDescriptorImageInfo *pImageInfo; } VkWriteDescriptorSet;
static int qs_scene_w = 1;
#define QPG_VIEWS 4
#define QPG_SETS 65536
struct qpg_img { uint64_t img; };
static struct { pthread_mutex_t lock; struct { uint64_t view, img; } view[QPG_VIEWS]; struct q1_sizes set; } qpg = {PTHREAD_MUTEX_INITIALIZER};
static struct qpg_img *qpg_find(uint64_t i) { static struct qpg_img e; e.img = i; return &e; }
@WRITES@
@OF@
int main(void)
{
	// the panel's set is written once; 60000 others after it, of any number, take nothing from it (2026-12-25)
	const uint64_t page = 0x7f28013830ull, view = 0x7f20f2c5a0ull;
	qpg.view[2].view = view, qpg.view[2].img = 7;
	for (uint64_t i = 0; i < 60000; i++) {
		VkDescriptorImageInfo ii = {i ? 0x7f30000000ull + i * 16 : view};
		VkWriteDescriptorSet w = {i ? 0x7f40000000ull + i * 48 : page, 9, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii};
		qpg_note_writes(1, &w);
		if (!qpg_of_set(page) || qpg_of_set(page)->img != 7 || (i && qpg_of_set(w.dstSet))) {
			printf("lost after %%llu\n", (unsigned long long)i);
			return 1;
		}
	}
	return 0;
}
"""


def test_a_still_panel_stays_known(root, build_native):
    s = (Path(root) / "src/vklayer-steamvr/quest1_pagecut.c").read_text(encoding="utf-8")
    code = (SETS % Path(root).as_posix()).replace("@WRITES@", cut(s, "//! vkUpdateDescriptorSets", "//! vkCmdPipelineBarrier"))
    code = code.replace("@OF@", cut(s, "//! Under qpg.lock: the image that `set` has at binding 9", "//! Under qpg.lock: the place of an image"))
    r = subprocess.run([build_native(code, lang="c", flags=["-pthread"])], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout


NAMED = r"""
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint64_t VkPipeline;
enum q1w_kind { Q1W_NONE };
struct qk_look { int x; };
@TABLE@
@NAME@
int main(void)
{
	const VkPipeline mine = 0x7f0010;
	qd_named_put(mine, "mine", 20, false, Q1W_NONE, NULL);
	// 100 alive at a time, 20000 in all, spread as a heap spreads them
	for (uint64_t i = 0; i < 20000; i++) {
		VkPipeline p = 0x100000 + i * 112;
		if (p == mine)
			continue;
		qd_named_put(p, "new", 32, false, Q1W_NONE, NULL);
		if (i >= 100) {
			if (p - 100 * 112 != mine)
				qd_named_forget(p - 100 * 112);
			if (qd_pipeline_name(p - 100 * 112))
				return printf("%d: a destroyed one is known\n", (int)i), 1;
		}
		for (uint64_t k = 0; k < 100 && k <= i; k += 7)
			if (!qd_pipeline_name(p - k * 112))
				return printf("%d: one that lives is not known\n", (int)i), 1;
		if (!qd_pipeline_name(mine) || strcmp(qd_pipeline_name(mine), "mine"))
			return printf("%d: the first one is lost\n", (int)i), 1;
		qd_named_forget(3); // never put: nothing changes
	}
	return 0;
}
"""


def test_a_new_pipeline_is_known_whatever_was_destroyed(root, build_native):
    s = (Path(root) / "src/vklayer-steamvr/quest1_compat_pipelines.c").read_text(encoding="utf-8")
    code = NAMED.replace("@TABLE@", cut(s, "#define QD_NAMED_PIPES", "//! Whether ci draws the play area"))
    code = code.replace("@NAME@", cut(s, "static const char *qd_pipeline_name(", "//! What of the play area"))
    r = subprocess.run([build_native(code, lang="c", flags=["-pthread"])], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
