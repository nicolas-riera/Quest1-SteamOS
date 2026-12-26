"""src/vaapi/quest1_drv_video.c: the H.264 parameter sets it writes back."""
import subprocess
from pathlib import Path


def test_the_largest_pps_fits(root, build_native):
    """A PPS with scaling lists (High profile web video) was up to 199 bytes, copied into 64: Chromium's GPU process
    wrote past the decoder's structure (2026-12-22). The worst lists here: every step the longest code, then zeros, which
    emulation prevention makes longer."""
    src = (Path(root) / "src/vaapi/quest1_drv_video.c").read_text(encoding="utf-8")
    sizes = src[src.index("#define RBSP_MAX"):src.index("#define OUTT")]
    code = src[src.index("struct bw {"):src.index("static bool flat(")]
    assert "pps[PPS_MAX]; // the last ones sent" in src and "uint8_t sps[64], pps[PPS_MAX];" in src
    text = """
#include <stdint.h>
#include <stdio.h>
#include <string.h>
%s
%s
int main(void)
{
	uint8_t raster[64], out[PPS_MAX];
	for (int kind = 0; kind < 3; kind++) {
		struct bw b = {0};
		put(&b, 0, 160); // more than the fields before the lists
		for (int l = 0; l < 8; l++) {
			const uint8_t *zz = l < 6 ? zigzag4 : zigzag8;
			int n = l < 6 ? 16 : 64;
			for (int j = 0; j < n; j++)
				raster[zz[j]] = kind == 0 ? (j & 1 ? 8 : 136) : kind == 1 ? 8 + 64 * (j & 1) : 8;
			put(&b, 1, 1);
			scaling_list(&b, raster, zz, n);
		}
		se(&b, -12);
		if (b.bits / 8 >= sizeof(b.buf))
			return printf("lists cut at %%u bits\\n", b.bits), 1;
		size_t k = nal(out, sizeof(out), 0x68, &b);
		if (k + 2 >= sizeof(out))
			return printf("NAL unit cut at %%zu bytes\\n", k), 1;
	}
	// nothing but zeros: one byte more for every two
	struct bw z = {0};
	z.bits = (RBSP_MAX - 1) * 8;
	size_t k = nal(out, sizeof(out), 0x68, &z);
	return k < RBSP_MAX * 3 / 2 || k + 2 > sizeof(out) ? printf("zeros: %%zu bytes\\n", k), 1 : 0;
}
""" % (sizes, code)
    r = subprocess.run([build_native(text, lang="c", flags=["-Wno-unused-function"])], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout


OBJECTS = r"""
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int VAStatus, VAProfile, VAEntrypoint, VABufferType;
typedef unsigned VAGenericID, VAConfigID, VAContextID, VABufferID, VASurfaceID, VAImageID;
typedef struct { int type; unsigned value; } VAConfigAttrib;
typedef struct { void *pDriverData; } *VADriverContextP;
typedef struct { uint32_t fourcc, byte_order, bits_per_pixel; } VAImageFormat;
typedef struct { VAImageID image_id; VAImageFormat format; VABufferID buf; uint16_t width, height; uint32_t data_size, num_planes, pitches[3], offsets[3]; } VAImage;
enum { VA_STATUS_SUCCESS, VA_STATUS_ERROR_ALLOCATION_FAILED, VA_STATUS_ERROR_UNSUPPORTED_ENTRYPOINT, VA_STATUS_ERROR_UNSUPPORTED_RT_FORMAT,
       VA_STATUS_ERROR_INVALID_CONFIG, VA_STATUS_ERROR_INVALID_CONTEXT, VA_STATUS_ERROR_INVALID_BUFFER, VA_STATUS_ERROR_INVALID_IMAGE, VA_STATUS_ERROR_HW_BUSY };
enum { VAProfileNone, VAProfileH264High, VAProfileVP9Profile0, VAEntrypointVideoProc, VAEntrypointVLD, VAConfigAttribRTFormat, VAImageBufferType,
       V4L2_PIX_FMT_VP9, V4L2_PIX_FMT_H264, VA_LSB_FIRST };
#define VA_RT_FORMAT_YUV420 1
#define VA_INVALID_ID 0xffffffffu
#define FOURCC_NV12 0
#define AL(x, a) (((x) + (a) - 1) / (a) * (a))
struct surface { uint32_t pitch[2], offset[2]; size_t size; uint8_t *map; };
static int decoders, blocks;
struct dec { int x; };
static struct dec *dec_open(uint32_t w, uint32_t h, int f) { static struct dec d; (void)w; (void)h; (void)f; decoders++; return &d; }
static void dec_close(struct dec *d) { decoders -= d != NULL; }
static bool supported(VAProfile p, VAEntrypoint e) { (void)p; (void)e; return true; }
static void *counted(void *p) { blocks += p != NULL; return p; }
#define calloc(n, s) counted(calloc(n, s))
#define malloc(n) counted(malloc(n))
#define free(p) (blocks -= (p) != NULL, free(p))
@TYPES@
struct context { struct obj o; @CFG@
	uint32_t w, h; void *slices, *sp, *bits; struct dec *dec; };
struct drv { pthread_mutex_t lock; void *obj[MAXOBJ]; };
#define DRV(ctx) ((struct drv *)(ctx)->pDriverData)
@CODE@
#define NEED(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void)
{
	static struct drv d = {PTHREAD_MUTEX_INITIALIZER};
	__typeof__(*(VADriverContextP)0) c = {&d};
	VAConfigID cfg, other;
	VAContextID x, y;
	VABufferID b, sixth = VA_INVALID_ID;
	VAImage im;
	// the context has its own copy of the config, which may be destroyed before it
	NEED(!CreateConfig(&c, VAProfileVP9Profile0, VAEntrypointVLD, NULL, 0, &cfg) && !CreateContext(&c, cfg, 64, 64, 0, NULL, 0, &x));
	struct context *ctx = obj_get(&d, x, O_CONTEXT);
	struct config *made = obj_get(&d, cfg, O_CONFIG);
	NEED(sizeof(ctx->cfg) == sizeof(*made) && !memcmp(&ctx->cfg, made, sizeof(*made)));
	int n = 0;
	while (n < 2 * MAXOBJ && !CreateBuffer(&c, x, 0, 16, 1, NULL, &b))
		if (n++ == 5)
			sixth = b;
	NEED(n > 5 && n < MAXOBJ);
	const int full = blocks;
	NEED(CreateBuffer(&c, x, 0, 16, 1, NULL, &b) && blocks == full);
	NEED(CreateConfig(&c, VAProfileH264High, VAEntrypointVLD, NULL, 0, &other) && blocks == full);
	NEED(CreateContext(&c, cfg, 64, 64, 0, NULL, 0, &y) && blocks == full && decoders == 1);
	NEED(image_new(&c, NULL, 64, 64, VA_INVALID_ID, &im) && blocks == full);
	// an image needs two places: with one, neither stays taken
	NEED(!DestroyBuffer(&c, sixth));
	const int one = blocks;
	NEED(image_new(&c, NULL, 64, 64, VA_INVALID_ID, &im) && blocks == one);
	NEED(!CreateBuffer(&c, x, 0, 16, 1, NULL, &b) && b == sixth);
	return 0;
}
"""


def test_a_full_table_is_said_and_keeps_nothing(root, build_native):
    """The object was lost and the app told that all is well: for a context, with its decoder open."""
    s = (Path(root) / "src/vaapi/quest1_drv_video.c").read_text(encoding="utf-8")

    def function(name):
        at = s.index("static VAStatus " + name + "(")
        return s[at:s.index("\n}\n", at) + 3]
    cfg = next(l for l in s[s.index("struct context {"):].splitlines() if " cfg;" in l or "*cfg;" in l)
    types = s[s.index("enum { O_CONFIG"):s.index("struct surface {")] + s[s.index("struct buffer {"):s.index("struct dec;")]
    code = s[s.index("static VAGenericID obj_add("):s.index("// --- ION")] + "".join(
        function(n) for n in ("CreateConfig", "CreateContext", "CreateBuffer", "DestroyBuffer", "image_new"))
    exe = build_native(OBJECTS.replace("@TYPES@", types).replace("@CFG@", cfg).replace("@CODE@", code), lang="c", flags=["-pthread"])
    r = subprocess.run([exe], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
