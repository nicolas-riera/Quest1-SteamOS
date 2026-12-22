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
