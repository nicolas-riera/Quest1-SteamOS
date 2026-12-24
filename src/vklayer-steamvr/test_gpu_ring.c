// test_gpu_ring.c: the processes put below vrcompositor on the GPU (quest1_gpu_ring.h). Exits non-zero on a failure.
#include "quest1_gpu_ring.h"

#include <stdio.h>

int main(void)
{
	int fails = 0;
	struct
	{
		const char *prog;
		bool browser, low;
	} c[] = {
	    {"chrome", false, true},          // Chromium's GPU process (WebGL held vrcompositor at 41 fps, 2026-12-21)
	    {"steamwebhelper", false, true},  // Steam's GPU process and renderers
	    {"steamwebhelper", true, false},  // Steam's browser process stays next to vrcompositor
	    {"vrwebhelper", false, true},     // SteamVR's UI
	    {"vrcompositor", false, false},   // the compositor itself
	    {"q1apps", false, false},         // our overlays
	    {"chromium", false, false},       // only the Flatpak's process name
	    {NULL, false, false},
	};
	for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++)
		if (q1_low_ring_process(c[i].prog, c[i].browser) != c[i].low) {
			fprintf(stderr, "FAIL %s (browser %d): expected %s\n", c[i].prog ? c[i].prog : "(null)", c[i].browser,
			        c[i].low ? "low" : "default");
			fails++;
		}
	for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) // vrcompositor alone is above the others
		fails += q1_high_ring_process(c[i].prog) != (c[i].prog && !strcmp(c[i].prog, "vrcompositor"));
	for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) // SteamVR's pages alone wait for the GPU
		fails += (q1_submits_ahead(c[i].prog) != 0) != (c[i].prog && !strcmp(c[i].prog, "vrwebhelper"));
	if (fails)
		return 1;
	printf("ok\n");
	return 0;
}
