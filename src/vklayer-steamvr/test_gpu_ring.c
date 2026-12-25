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
	    {"q1-ptprovider", false, false},  // the cameras' picture for the room view, beside it
	    {"streaming_client", false, false}, // a 2D stream's pictures, beside it too (issue #184)
	    {"vrlink", false, false},         // Steam Link VR's client: vrcompositor copies its pictures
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
	// vrcompositor, the cameras' picture and a 2D stream's are above the others
	for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++)
		fails += q1_high_ring_process(c[i].prog) !=
		         (c[i].prog && (!strcmp(c[i].prog, "vrcompositor") || !strcmp(c[i].prog, "q1-ptprovider") || !strcmp(c[i].prog, "streaming_client")));
	if (fails)
		return 1;
	printf("ok\n");
	return 0;
}
