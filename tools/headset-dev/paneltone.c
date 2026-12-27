// paneltone.c: the display engine's last table (DSPP PGC, 1024 entries a colour), for issue #273.
//   paneltone flat V [G B]  every pixel of both panels at V (0-255), or at R G B, whatever is shown
//   paneltone loop       the same words, one command a line on stdin; answers "ok" or "no"; the table goes at the end
//   paneltone curve FILE 1024 numbers 0-1023, one a line: the same for the three colours
//   paneltone off        the table out of the way
// Build: aarch64-linux-gnu-gcc -O2 -static -I src/monado/src/xrt/compositor/main/msm paneltone.c -o paneltone
// Bench only: Monado keeps showing its pictures meanwhile, a new table is taken with the next one.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <linux/types.h>
#include "msm_mdp.h"
static int fd = -1;
static uint32_t lut[3][1024];
static int put(int off)
{
	struct mdp_pgc_lut_data_v1_7 d = {.len = 1024, .c0_data = lut[1], .c1_data = lut[2], .c2_data = lut[0]};
	struct msmfb_mdp_pp pp;
	if (off) // (the driver reads the table even to turn it off)
		for (int c = 0; c < 3; c++) for (int i = 0; i < 1024; i++) lut[c][i] = i;
	memset(&pp, 0, sizeof(pp));
	pp.op = mdp_op_lut_cfg;
	pp.data.lut_cfg_data.lut_type = mdp_lut_pgc;
	struct mdp_pgc_lut_data *g = &pp.data.lut_cfg_data.data.pgc_lut_data;
	g->version = mdp_pgc_v1_7;
	g->block = MDP_LOGICAL_BLOCK_DISP_0;
	g->flags = off ? MDP_PP_OPS_DISABLE | MDP_PP_OPS_WRITE : MDP_PP_OPS_WRITE | MDP_PP_OPS_ENABLE;
	g->cfg_payload = &d;
	if (ioctl(fd, MSMFB_MDP_PP, &pp) < 0) { fprintf(stderr, "PGC: %s\n", strerror(errno)); return 1; }
	return 0;
}
static int one(char *line)
{
	char w[16] = "", p[200] = "";
	float v[3];
	if (sscanf(line, "%15s", w) != 1) return 2;
	if (!strcmp(w, "off")) return put(1);
	if (!strcmp(w, "flat")) {
		const int k = sscanf(line, "%*s %f %f %f", &v[0], &v[1], &v[2]);
		if (k != 1 && k != 3) return 2;
		if (k == 1) v[1] = v[2] = v[0];
		for (int c = 0; c < 3; c++) {
			if (v[c] < 0 || v[c] > 255) return 2;
			for (int i = 0; i < 1024; i++) lut[c][i] = (uint32_t)(v[c] * 1023 / 255 + .5f);
		}
		return put(0);
	}
	if (!strcmp(w, "curve") && sscanf(line, "%*s %199s", p) == 1) {
		FILE *f = fopen(p, "r");
		if (!f) return 1;
		int bad = 0;
		for (int i = 0; i < 1024 && !bad; i++) bad = fscanf(f, "%u", &lut[0][i]) != 1 || lut[0][i] > 1023;
		fclose(f);
		if (bad) return 1;
		memcpy(lut[1], lut[0], sizeof(lut[0]));
		memcpy(lut[2], lut[0], sizeof(lut[0]));
		return put(0);
	}
	return 2;
}
int main(int n, char **a)
{
	char line[256] = "";
	if (n < 2) return 2;
	if ((fd = open("/dev/fb0", O_RDWR)) < 0) { perror("fb0"); return 1; }
	if (!strcmp(a[1], "loop")) {
		while (fgets(line, sizeof(line), stdin)) { puts(one(line) ? "no" : "ok"); fflush(stdout); }
		return put(1);
	}
	for (int i = 1; i < n; i++) { strncat(line, a[i], 200 - strlen(line)); strcat(line, " "); }
	return one(line);
}
