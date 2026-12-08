/*
 * q1hexagon: libhexagon.so for trackingservice's two tracking engines (docs/hand-tracking.md, section 17). A bionic
 * library, built like q1engines (build.sh), bound over /system/lib64/libhexagon.so in trackingservice's namespace with
 * Meta's own (the Quest 1's) at Q1_HEXAGON.
 *
 * libhexagon.so is the ARM side of the tracking DSP code (FastRPC to the ADSP's libhexagon_skel.so). Both engines'
 * boltlib open it by name, so they share one: the Quest 1's engine gets every function of the Quest 1's library, called
 * straight through (a jump that keeps the arguments as they are). The v72 engine also looks up functions the Quest
 * 1's does not have (2026-12-08: "Fatal error: boltlib: missing symbol libhexagon.so:dfs_init" as the hands started):
 * the names after the forwarded ones, taken from the v72 engine's strings (hexagon_*, Hexagon*, dfs_*, boltCvp_*, boltEva_*) minus the
 * Quest 1 library's exports. Each is a stub that logs its first call and returns 0 (AEE_SUCCESS).
 *
 * The two name lists are generated from the libraries (nm -D of the Quest 1's, strings of the v72 engine).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>

#define EXPORT __attribute__((visibility("default")))
#define Q1_HEXAGON "/data/quest1/engines/libhexagon_q1.so"

static const char *const fwd_name[167] = {
	"HexagonCaptureClearFunctionToggles",
	"HexagonCaptureDisableAllFunctions",
	"HexagonCaptureDisableFunction",
	"HexagonCaptureEnabled",
	"HexagonCaptureEnableFunction",
	"HexagonCaptureRegisterSetUseSFRPC",
	"HexagonCaptureStart",
	"HexagonCaptureStop",
	"hexagon_close",
	"hexagon_computeOrbDesc",
	"hexagon_computeOrbDesc2xScale",
	"hexagon_computeOrbDesc2xScale_if",
	"hexagon_computeOrbDesc_if",
	"hexagon_descriptorIndexSearch",
	"hexagon_descriptorIndexSearch_if",
	"hexagon_dspEater2",
	"hexagon_dspEater2_if",
	"hexagon_dspEaterSetup",
	"hexagon_dspEaterSetup_if",
	"hexagon_dspEaterTeardown",
	"hexagon_dspEaterTeardown_if",
	"hexagon_gammaCompression",
	"hexagon_gammaCompression_if",
	"hexagon_getABIVersion",
	"HexagonGetABIVersion",
	"hexagon_getABIVersion_if",
	"hexagon_getDspVersion",
	"hexagon_getDspVersion_if",
	"hexagon_getNumOfHwThreads",
	"hexagon_getNumOfHwThreads_if",
	"hexagon_getRevision",
	"HexagonGetRevision",
	"hexagon_getRevision_if",
	"hexagon_hapMemGetStats",
	"hexagon_hapMemGetStats_if",
	"hexagon_harrisCornerIndexedSlices",
	"hexagon_harrisCornerIndexedSlices_if",
	"hexagon_hvxOff",
	"hexagon_hvxOff_if",
	"hexagon_hvxOn",
	"hexagon_hvxOn_if",
	"hexagon_hvxOnWithMips",
	"hexagon_hvxOnWithMips_if",
	"hexagon_init",
	"hexagon_lineSrch",
	"hexagon_lineSrch_if",
	"hexagon_logDestroy",
	"hexagon_logDestroy_if",
	"hexagon_logInit",
	"hexagon_logInit_if",
	"hexagon_logStart",
	"hexagon_logStart_if",
	"hexagon_logStop",
	"hexagon_logStop_if",
	"hexagon_mapIonMemory",
	"hexagon_mapIonMemory_if",
	"hexagon_memtest",
	"hexagon_memtest_if",
	"hexagon_nnAddConstNode",
	"hexagon_nnAddConstNode_if",
	"hexagon_nnAddConstNodes",
	"hexagon_nnAddConstNodes_if",
	"hexagon_nnAddConstNodesV2",
	"hexagon_nnAddConstNodesV2_if",
	"hexagon_nnAddHTASubgraphNode",
	"hexagon_nnAddHTASubgraphNode_if",
	"hexagon_nnAddNode",
	"hexagon_nnAddNodeByOpName",
	"hexagon_nnAddNodeByOpName_if",
	"hexagon_nnAddNode_if",
	"hexagon_nnAddNodesByOpName",
	"hexagon_nnAddNodesByOpName_if",
	"hexagon_nnDestroy",
	"hexagon_nnDestroy_if",
	"hexagon_nnExecute",
	"hexagon_nnExecuteEx",
	"hexagon_nnExecuteEx_if",
	"hexagon_nnExecute_if",
	"hexagon_nnExecutorchCreateModel",
	"hexagon_nnExecutorchCreateModel_if",
	"hexagon_nnFetchIntermediateOutput",
	"hexagon_nnFetchIntermediateOutput_if",
	"hexagon_nnFlatbuffersDestroy",
	"hexagon_nnFlatbuffersDestroy_if",
	"hexagon_nnFlatbuffersGetLog",
	"hexagon_nnFlatbuffersGetLog_if",
	"hexagon_nnFlatbuffersGetLogSize",
	"hexagon_nnFlatbuffersGetLogSize_if",
	"hexagon_nnFlatbuffersGetPerfInfo",
	"hexagon_nnFlatbuffersGetPerfInfo_if",
	"hexagon_nnFlatbuffersInit",
	"hexagon_nnFlatbuffersInit_if",
	"hexagon_nnFlatbuffersRun",
	"hexagon_nnFlatbuffersRunDebug",
	"hexagon_nnFlatbuffersRunDebug_if",
	"hexagon_nnFlatbuffersRun_if",
	"hexagon_nnFlatbuffersSetDebugLevel",
	"hexagon_nnFlatbuffersSetDebugLevel_if",
	"hexagon_nnGetLog",
	"hexagon_nnGetLog_if",
	"hexagon_nnGetLogSize",
	"hexagon_nnGetLogSize_if",
	"hexagon_nnGetMemoryUsage",
	"hexagon_nnGetMemoryUsage_if",
	"hexagon_nnGetPerfInfo",
	"hexagon_nnGetPerfInfo_if",
	"hexagon_nnInit",
	"hexagon_nnInit_if",
	"hexagon_nnPrepare",
	"hexagon_nnPrepare_if",
	"hexagon_nnResetPerfInfo",
	"hexagon_nnResetPerfInfo_if",
	"hexagon_nnSetDebugLevel",
	"hexagon_nnSetDebugLevel_if",
	"hexagon_nnStart",
	"hexagon_nnStart_if",
	"hexagon_nnStop",
	"hexagon_nnStop_if",
	"hexagon_nnThreadPoolLogDeinit",
	"hexagon_nnThreadPoolLogDeinit_if",
	"hexagon_nnThreadPoolLogInit",
	"hexagon_nnThreadPoolLogInit_if",
	"hexagon_nnVersion",
	"hexagon_nnVersionCheck",
	"hexagon_nnVersionCheck_if",
	"hexagon_nnVersion_if",
	"hexagon_open",
	"hexagon_orbDeinit",
	"hexagon_orbDeinit_if",
	"hexagon_orbInit",
	"hexagon_orbInit_if",
	"hexagon_patchDeinit",
	"hexagon_patchDeinit_if",
	"hexagon_patchInit",
	"hexagon_patchInit_if",
	"hexagon_patchSrch",
	"hexagon_patchSrch_if",
	"hexagon_patchWarpSrch",
	"hexagon_patchWarpSrch_if",
	"hexagon_pyr2x2",
	"hexagon_pyr2x2_if",
	"hexagon_pyr3x3",
	"hexagon_pyr3x3_if",
	"hexagon_raw10ToRaw8",
	"hexagon_raw10ToRaw8_if",
	"HexagonRPCMemAlloc",
	"HexagonRPCMemDeinit",
	"HexagonRPCMemFree",
	"HexagonRPCMemInit",
	"hexagon_rpcMemTest",
	"hexagon_rpcMemTest_if",
	"HexagonRPCMemToFD",
	"HexagonRPCPersistentMemMap",
	"HexagonRPCPersistentMemUnmap",
	"hexagon_setDspPriority",
	"hexagon_setDspPriority_if",
	"hexagon_shutdown",
	"hexagon_skel_handle_invoke",
	"HexagonVersionCheck",
	"rpcmem_alloc",
	"rpcmem_alloc_internal",
	"rpcmem_deinit",
	"rpcmem_free",
	"rpcmem_free_internal",
	"rpcmem_init",
	"rpcmem_to_fd",
	"rpcmem_to_fd_internal",
};
__attribute__((visibility("hidden"))) void *q1h_fwd[167];

static long fwd_missing(void)
{
	return -1;
}

__attribute__((constructor)) static void q1h_init(void)
{
	void *lib = dlopen(Q1_HEXAGON, RTLD_NOW | RTLD_LOCAL);
	if (!lib)
		fprintf(stderr, "q1hexagon: %s\n", dlerror());
	int lost = 0;
	for (unsigned i = 0; i < sizeof(fwd_name) / sizeof(fwd_name[0]); i++) {
		q1h_fwd[i] = lib ? dlsym(lib, fwd_name[i]) : NULL;
		if (!q1h_fwd[i]) {
			q1h_fwd[i] = (void *)fwd_missing;
			lost++;
		}
	}
	fprintf(stderr, "q1hexagon: %u functions of the Quest 1's library, %d not found\n",
	        (unsigned)(sizeof(fwd_name) / sizeof(fwd_name[0])), lost);
}

/* the jumps: x16 = q1h_fwd[i], branch; the arguments and the return go untouched */
__asm__(".text\n"
	".global HexagonCaptureClearFunctionToggles\n.type HexagonCaptureClearFunctionToggles, %function\nHexagonCaptureClearFunctionToggles:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #0]\n\tbr x16\n"
	".global HexagonCaptureDisableAllFunctions\n.type HexagonCaptureDisableAllFunctions, %function\nHexagonCaptureDisableAllFunctions:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #8]\n\tbr x16\n"
	".global HexagonCaptureDisableFunction\n.type HexagonCaptureDisableFunction, %function\nHexagonCaptureDisableFunction:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #16]\n\tbr x16\n"
	".global HexagonCaptureEnabled\n.type HexagonCaptureEnabled, %function\nHexagonCaptureEnabled:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #24]\n\tbr x16\n"
	".global HexagonCaptureEnableFunction\n.type HexagonCaptureEnableFunction, %function\nHexagonCaptureEnableFunction:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #32]\n\tbr x16\n"
	".global HexagonCaptureRegisterSetUseSFRPC\n.type HexagonCaptureRegisterSetUseSFRPC, %function\nHexagonCaptureRegisterSetUseSFRPC:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #40]\n\tbr x16\n"
	".global HexagonCaptureStart\n.type HexagonCaptureStart, %function\nHexagonCaptureStart:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #48]\n\tbr x16\n"
	".global HexagonCaptureStop\n.type HexagonCaptureStop, %function\nHexagonCaptureStop:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #56]\n\tbr x16\n"
	".global hexagon_close\n.type hexagon_close, %function\nhexagon_close:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #64]\n\tbr x16\n"
	".global hexagon_computeOrbDesc\n.type hexagon_computeOrbDesc, %function\nhexagon_computeOrbDesc:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #72]\n\tbr x16\n"
	".global hexagon_computeOrbDesc2xScale\n.type hexagon_computeOrbDesc2xScale, %function\nhexagon_computeOrbDesc2xScale:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #80]\n\tbr x16\n"
	".global hexagon_computeOrbDesc2xScale_if\n.type hexagon_computeOrbDesc2xScale_if, %function\nhexagon_computeOrbDesc2xScale_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #88]\n\tbr x16\n"
	".global hexagon_computeOrbDesc_if\n.type hexagon_computeOrbDesc_if, %function\nhexagon_computeOrbDesc_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #96]\n\tbr x16\n"
	".global hexagon_descriptorIndexSearch\n.type hexagon_descriptorIndexSearch, %function\nhexagon_descriptorIndexSearch:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #104]\n\tbr x16\n"
	".global hexagon_descriptorIndexSearch_if\n.type hexagon_descriptorIndexSearch_if, %function\nhexagon_descriptorIndexSearch_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #112]\n\tbr x16\n"
	".global hexagon_dspEater2\n.type hexagon_dspEater2, %function\nhexagon_dspEater2:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #120]\n\tbr x16\n"
	".global hexagon_dspEater2_if\n.type hexagon_dspEater2_if, %function\nhexagon_dspEater2_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #128]\n\tbr x16\n"
	".global hexagon_dspEaterSetup\n.type hexagon_dspEaterSetup, %function\nhexagon_dspEaterSetup:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #136]\n\tbr x16\n"
	".global hexagon_dspEaterSetup_if\n.type hexagon_dspEaterSetup_if, %function\nhexagon_dspEaterSetup_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #144]\n\tbr x16\n"
	".global hexagon_dspEaterTeardown\n.type hexagon_dspEaterTeardown, %function\nhexagon_dspEaterTeardown:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #152]\n\tbr x16\n"
	".global hexagon_dspEaterTeardown_if\n.type hexagon_dspEaterTeardown_if, %function\nhexagon_dspEaterTeardown_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #160]\n\tbr x16\n"
	".global hexagon_gammaCompression\n.type hexagon_gammaCompression, %function\nhexagon_gammaCompression:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #168]\n\tbr x16\n"
	".global hexagon_gammaCompression_if\n.type hexagon_gammaCompression_if, %function\nhexagon_gammaCompression_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #176]\n\tbr x16\n"
	".global hexagon_getABIVersion\n.type hexagon_getABIVersion, %function\nhexagon_getABIVersion:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #184]\n\tbr x16\n"
	".global HexagonGetABIVersion\n.type HexagonGetABIVersion, %function\nHexagonGetABIVersion:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #192]\n\tbr x16\n"
	".global hexagon_getABIVersion_if\n.type hexagon_getABIVersion_if, %function\nhexagon_getABIVersion_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #200]\n\tbr x16\n"
	".global hexagon_getDspVersion\n.type hexagon_getDspVersion, %function\nhexagon_getDspVersion:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #208]\n\tbr x16\n"
	".global hexagon_getDspVersion_if\n.type hexagon_getDspVersion_if, %function\nhexagon_getDspVersion_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #216]\n\tbr x16\n"
	".global hexagon_getNumOfHwThreads\n.type hexagon_getNumOfHwThreads, %function\nhexagon_getNumOfHwThreads:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #224]\n\tbr x16\n"
	".global hexagon_getNumOfHwThreads_if\n.type hexagon_getNumOfHwThreads_if, %function\nhexagon_getNumOfHwThreads_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #232]\n\tbr x16\n"
	".global hexagon_getRevision\n.type hexagon_getRevision, %function\nhexagon_getRevision:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #240]\n\tbr x16\n"
	".global HexagonGetRevision\n.type HexagonGetRevision, %function\nHexagonGetRevision:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #248]\n\tbr x16\n"
	".global hexagon_getRevision_if\n.type hexagon_getRevision_if, %function\nhexagon_getRevision_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #256]\n\tbr x16\n"
	".global hexagon_hapMemGetStats\n.type hexagon_hapMemGetStats, %function\nhexagon_hapMemGetStats:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #264]\n\tbr x16\n"
	".global hexagon_hapMemGetStats_if\n.type hexagon_hapMemGetStats_if, %function\nhexagon_hapMemGetStats_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #272]\n\tbr x16\n"
	".global hexagon_harrisCornerIndexedSlices\n.type hexagon_harrisCornerIndexedSlices, %function\nhexagon_harrisCornerIndexedSlices:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #280]\n\tbr x16\n"
	".global hexagon_harrisCornerIndexedSlices_if\n.type hexagon_harrisCornerIndexedSlices_if, %function\nhexagon_harrisCornerIndexedSlices_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #288]\n\tbr x16\n"
	".global hexagon_hvxOff\n.type hexagon_hvxOff, %function\nhexagon_hvxOff:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #296]\n\tbr x16\n"
	".global hexagon_hvxOff_if\n.type hexagon_hvxOff_if, %function\nhexagon_hvxOff_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #304]\n\tbr x16\n"
	".global hexagon_hvxOn\n.type hexagon_hvxOn, %function\nhexagon_hvxOn:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #312]\n\tbr x16\n"
	".global hexagon_hvxOn_if\n.type hexagon_hvxOn_if, %function\nhexagon_hvxOn_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #320]\n\tbr x16\n"
	".global hexagon_hvxOnWithMips\n.type hexagon_hvxOnWithMips, %function\nhexagon_hvxOnWithMips:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #328]\n\tbr x16\n"
	".global hexagon_hvxOnWithMips_if\n.type hexagon_hvxOnWithMips_if, %function\nhexagon_hvxOnWithMips_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #336]\n\tbr x16\n"
	".global hexagon_init\n.type hexagon_init, %function\nhexagon_init:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #344]\n\tbr x16\n"
	".global hexagon_lineSrch\n.type hexagon_lineSrch, %function\nhexagon_lineSrch:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #352]\n\tbr x16\n"
	".global hexagon_lineSrch_if\n.type hexagon_lineSrch_if, %function\nhexagon_lineSrch_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #360]\n\tbr x16\n"
	".global hexagon_logDestroy\n.type hexagon_logDestroy, %function\nhexagon_logDestroy:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #368]\n\tbr x16\n"
	".global hexagon_logDestroy_if\n.type hexagon_logDestroy_if, %function\nhexagon_logDestroy_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #376]\n\tbr x16\n"
	".global hexagon_logInit\n.type hexagon_logInit, %function\nhexagon_logInit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #384]\n\tbr x16\n"
	".global hexagon_logInit_if\n.type hexagon_logInit_if, %function\nhexagon_logInit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #392]\n\tbr x16\n"
	".global hexagon_logStart\n.type hexagon_logStart, %function\nhexagon_logStart:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #400]\n\tbr x16\n"
	".global hexagon_logStart_if\n.type hexagon_logStart_if, %function\nhexagon_logStart_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #408]\n\tbr x16\n"
	".global hexagon_logStop\n.type hexagon_logStop, %function\nhexagon_logStop:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #416]\n\tbr x16\n"
	".global hexagon_logStop_if\n.type hexagon_logStop_if, %function\nhexagon_logStop_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #424]\n\tbr x16\n"
	".global hexagon_mapIonMemory\n.type hexagon_mapIonMemory, %function\nhexagon_mapIonMemory:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #432]\n\tbr x16\n"
	".global hexagon_mapIonMemory_if\n.type hexagon_mapIonMemory_if, %function\nhexagon_mapIonMemory_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #440]\n\tbr x16\n"
	".global hexagon_memtest\n.type hexagon_memtest, %function\nhexagon_memtest:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #448]\n\tbr x16\n"
	".global hexagon_memtest_if\n.type hexagon_memtest_if, %function\nhexagon_memtest_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #456]\n\tbr x16\n"
	".global hexagon_nnAddConstNode\n.type hexagon_nnAddConstNode, %function\nhexagon_nnAddConstNode:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #464]\n\tbr x16\n"
	".global hexagon_nnAddConstNode_if\n.type hexagon_nnAddConstNode_if, %function\nhexagon_nnAddConstNode_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #472]\n\tbr x16\n"
	".global hexagon_nnAddConstNodes\n.type hexagon_nnAddConstNodes, %function\nhexagon_nnAddConstNodes:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #480]\n\tbr x16\n"
	".global hexagon_nnAddConstNodes_if\n.type hexagon_nnAddConstNodes_if, %function\nhexagon_nnAddConstNodes_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #488]\n\tbr x16\n"
	".global hexagon_nnAddConstNodesV2\n.type hexagon_nnAddConstNodesV2, %function\nhexagon_nnAddConstNodesV2:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #496]\n\tbr x16\n"
	".global hexagon_nnAddConstNodesV2_if\n.type hexagon_nnAddConstNodesV2_if, %function\nhexagon_nnAddConstNodesV2_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #504]\n\tbr x16\n"
	".global hexagon_nnAddHTASubgraphNode\n.type hexagon_nnAddHTASubgraphNode, %function\nhexagon_nnAddHTASubgraphNode:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #512]\n\tbr x16\n"
	".global hexagon_nnAddHTASubgraphNode_if\n.type hexagon_nnAddHTASubgraphNode_if, %function\nhexagon_nnAddHTASubgraphNode_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #520]\n\tbr x16\n"
	".global hexagon_nnAddNode\n.type hexagon_nnAddNode, %function\nhexagon_nnAddNode:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #528]\n\tbr x16\n"
	".global hexagon_nnAddNodeByOpName\n.type hexagon_nnAddNodeByOpName, %function\nhexagon_nnAddNodeByOpName:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #536]\n\tbr x16\n"
	".global hexagon_nnAddNodeByOpName_if\n.type hexagon_nnAddNodeByOpName_if, %function\nhexagon_nnAddNodeByOpName_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #544]\n\tbr x16\n"
	".global hexagon_nnAddNode_if\n.type hexagon_nnAddNode_if, %function\nhexagon_nnAddNode_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #552]\n\tbr x16\n"
	".global hexagon_nnAddNodesByOpName\n.type hexagon_nnAddNodesByOpName, %function\nhexagon_nnAddNodesByOpName:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #560]\n\tbr x16\n"
	".global hexagon_nnAddNodesByOpName_if\n.type hexagon_nnAddNodesByOpName_if, %function\nhexagon_nnAddNodesByOpName_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #568]\n\tbr x16\n"
	".global hexagon_nnDestroy\n.type hexagon_nnDestroy, %function\nhexagon_nnDestroy:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #576]\n\tbr x16\n"
	".global hexagon_nnDestroy_if\n.type hexagon_nnDestroy_if, %function\nhexagon_nnDestroy_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #584]\n\tbr x16\n"
	".global hexagon_nnExecute\n.type hexagon_nnExecute, %function\nhexagon_nnExecute:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #592]\n\tbr x16\n"
	".global hexagon_nnExecuteEx\n.type hexagon_nnExecuteEx, %function\nhexagon_nnExecuteEx:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #600]\n\tbr x16\n"
	".global hexagon_nnExecuteEx_if\n.type hexagon_nnExecuteEx_if, %function\nhexagon_nnExecuteEx_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #608]\n\tbr x16\n"
	".global hexagon_nnExecute_if\n.type hexagon_nnExecute_if, %function\nhexagon_nnExecute_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #616]\n\tbr x16\n"
	".global hexagon_nnExecutorchCreateModel\n.type hexagon_nnExecutorchCreateModel, %function\nhexagon_nnExecutorchCreateModel:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #624]\n\tbr x16\n"
	".global hexagon_nnExecutorchCreateModel_if\n.type hexagon_nnExecutorchCreateModel_if, %function\nhexagon_nnExecutorchCreateModel_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #632]\n\tbr x16\n"
	".global hexagon_nnFetchIntermediateOutput\n.type hexagon_nnFetchIntermediateOutput, %function\nhexagon_nnFetchIntermediateOutput:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #640]\n\tbr x16\n"
	".global hexagon_nnFetchIntermediateOutput_if\n.type hexagon_nnFetchIntermediateOutput_if, %function\nhexagon_nnFetchIntermediateOutput_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #648]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersDestroy\n.type hexagon_nnFlatbuffersDestroy, %function\nhexagon_nnFlatbuffersDestroy:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #656]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersDestroy_if\n.type hexagon_nnFlatbuffersDestroy_if, %function\nhexagon_nnFlatbuffersDestroy_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #664]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersGetLog\n.type hexagon_nnFlatbuffersGetLog, %function\nhexagon_nnFlatbuffersGetLog:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #672]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersGetLog_if\n.type hexagon_nnFlatbuffersGetLog_if, %function\nhexagon_nnFlatbuffersGetLog_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #680]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersGetLogSize\n.type hexagon_nnFlatbuffersGetLogSize, %function\nhexagon_nnFlatbuffersGetLogSize:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #688]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersGetLogSize_if\n.type hexagon_nnFlatbuffersGetLogSize_if, %function\nhexagon_nnFlatbuffersGetLogSize_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #696]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersGetPerfInfo\n.type hexagon_nnFlatbuffersGetPerfInfo, %function\nhexagon_nnFlatbuffersGetPerfInfo:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #704]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersGetPerfInfo_if\n.type hexagon_nnFlatbuffersGetPerfInfo_if, %function\nhexagon_nnFlatbuffersGetPerfInfo_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #712]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersInit\n.type hexagon_nnFlatbuffersInit, %function\nhexagon_nnFlatbuffersInit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #720]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersInit_if\n.type hexagon_nnFlatbuffersInit_if, %function\nhexagon_nnFlatbuffersInit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #728]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersRun\n.type hexagon_nnFlatbuffersRun, %function\nhexagon_nnFlatbuffersRun:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #736]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersRunDebug\n.type hexagon_nnFlatbuffersRunDebug, %function\nhexagon_nnFlatbuffersRunDebug:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #744]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersRunDebug_if\n.type hexagon_nnFlatbuffersRunDebug_if, %function\nhexagon_nnFlatbuffersRunDebug_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #752]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersRun_if\n.type hexagon_nnFlatbuffersRun_if, %function\nhexagon_nnFlatbuffersRun_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #760]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersSetDebugLevel\n.type hexagon_nnFlatbuffersSetDebugLevel, %function\nhexagon_nnFlatbuffersSetDebugLevel:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #768]\n\tbr x16\n"
	".global hexagon_nnFlatbuffersSetDebugLevel_if\n.type hexagon_nnFlatbuffersSetDebugLevel_if, %function\nhexagon_nnFlatbuffersSetDebugLevel_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #776]\n\tbr x16\n"
	".global hexagon_nnGetLog\n.type hexagon_nnGetLog, %function\nhexagon_nnGetLog:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #784]\n\tbr x16\n"
	".global hexagon_nnGetLog_if\n.type hexagon_nnGetLog_if, %function\nhexagon_nnGetLog_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #792]\n\tbr x16\n"
	".global hexagon_nnGetLogSize\n.type hexagon_nnGetLogSize, %function\nhexagon_nnGetLogSize:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #800]\n\tbr x16\n"
	".global hexagon_nnGetLogSize_if\n.type hexagon_nnGetLogSize_if, %function\nhexagon_nnGetLogSize_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #808]\n\tbr x16\n"
	".global hexagon_nnGetMemoryUsage\n.type hexagon_nnGetMemoryUsage, %function\nhexagon_nnGetMemoryUsage:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #816]\n\tbr x16\n"
	".global hexagon_nnGetMemoryUsage_if\n.type hexagon_nnGetMemoryUsage_if, %function\nhexagon_nnGetMemoryUsage_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #824]\n\tbr x16\n"
	".global hexagon_nnGetPerfInfo\n.type hexagon_nnGetPerfInfo, %function\nhexagon_nnGetPerfInfo:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #832]\n\tbr x16\n"
	".global hexagon_nnGetPerfInfo_if\n.type hexagon_nnGetPerfInfo_if, %function\nhexagon_nnGetPerfInfo_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #840]\n\tbr x16\n"
	".global hexagon_nnInit\n.type hexagon_nnInit, %function\nhexagon_nnInit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #848]\n\tbr x16\n"
	".global hexagon_nnInit_if\n.type hexagon_nnInit_if, %function\nhexagon_nnInit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #856]\n\tbr x16\n"
	".global hexagon_nnPrepare\n.type hexagon_nnPrepare, %function\nhexagon_nnPrepare:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #864]\n\tbr x16\n"
	".global hexagon_nnPrepare_if\n.type hexagon_nnPrepare_if, %function\nhexagon_nnPrepare_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #872]\n\tbr x16\n"
	".global hexagon_nnResetPerfInfo\n.type hexagon_nnResetPerfInfo, %function\nhexagon_nnResetPerfInfo:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #880]\n\tbr x16\n"
	".global hexagon_nnResetPerfInfo_if\n.type hexagon_nnResetPerfInfo_if, %function\nhexagon_nnResetPerfInfo_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #888]\n\tbr x16\n"
	".global hexagon_nnSetDebugLevel\n.type hexagon_nnSetDebugLevel, %function\nhexagon_nnSetDebugLevel:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #896]\n\tbr x16\n"
	".global hexagon_nnSetDebugLevel_if\n.type hexagon_nnSetDebugLevel_if, %function\nhexagon_nnSetDebugLevel_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #904]\n\tbr x16\n"
	".global hexagon_nnStart\n.type hexagon_nnStart, %function\nhexagon_nnStart:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #912]\n\tbr x16\n"
	".global hexagon_nnStart_if\n.type hexagon_nnStart_if, %function\nhexagon_nnStart_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #920]\n\tbr x16\n"
	".global hexagon_nnStop\n.type hexagon_nnStop, %function\nhexagon_nnStop:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #928]\n\tbr x16\n"
	".global hexagon_nnStop_if\n.type hexagon_nnStop_if, %function\nhexagon_nnStop_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #936]\n\tbr x16\n"
	".global hexagon_nnThreadPoolLogDeinit\n.type hexagon_nnThreadPoolLogDeinit, %function\nhexagon_nnThreadPoolLogDeinit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #944]\n\tbr x16\n"
	".global hexagon_nnThreadPoolLogDeinit_if\n.type hexagon_nnThreadPoolLogDeinit_if, %function\nhexagon_nnThreadPoolLogDeinit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #952]\n\tbr x16\n"
	".global hexagon_nnThreadPoolLogInit\n.type hexagon_nnThreadPoolLogInit, %function\nhexagon_nnThreadPoolLogInit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #960]\n\tbr x16\n"
	".global hexagon_nnThreadPoolLogInit_if\n.type hexagon_nnThreadPoolLogInit_if, %function\nhexagon_nnThreadPoolLogInit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #968]\n\tbr x16\n"
	".global hexagon_nnVersion\n.type hexagon_nnVersion, %function\nhexagon_nnVersion:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #976]\n\tbr x16\n"
	".global hexagon_nnVersionCheck\n.type hexagon_nnVersionCheck, %function\nhexagon_nnVersionCheck:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #984]\n\tbr x16\n"
	".global hexagon_nnVersionCheck_if\n.type hexagon_nnVersionCheck_if, %function\nhexagon_nnVersionCheck_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #992]\n\tbr x16\n"
	".global hexagon_nnVersion_if\n.type hexagon_nnVersion_if, %function\nhexagon_nnVersion_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1000]\n\tbr x16\n"
	".global hexagon_open\n.type hexagon_open, %function\nhexagon_open:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1008]\n\tbr x16\n"
	".global hexagon_orbDeinit\n.type hexagon_orbDeinit, %function\nhexagon_orbDeinit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1016]\n\tbr x16\n"
	".global hexagon_orbDeinit_if\n.type hexagon_orbDeinit_if, %function\nhexagon_orbDeinit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1024]\n\tbr x16\n"
	".global hexagon_orbInit\n.type hexagon_orbInit, %function\nhexagon_orbInit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1032]\n\tbr x16\n"
	".global hexagon_orbInit_if\n.type hexagon_orbInit_if, %function\nhexagon_orbInit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1040]\n\tbr x16\n"
	".global hexagon_patchDeinit\n.type hexagon_patchDeinit, %function\nhexagon_patchDeinit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1048]\n\tbr x16\n"
	".global hexagon_patchDeinit_if\n.type hexagon_patchDeinit_if, %function\nhexagon_patchDeinit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1056]\n\tbr x16\n"
	".global hexagon_patchInit\n.type hexagon_patchInit, %function\nhexagon_patchInit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1064]\n\tbr x16\n"
	".global hexagon_patchInit_if\n.type hexagon_patchInit_if, %function\nhexagon_patchInit_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1072]\n\tbr x16\n"
	".global hexagon_patchSrch\n.type hexagon_patchSrch, %function\nhexagon_patchSrch:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1080]\n\tbr x16\n"
	".global hexagon_patchSrch_if\n.type hexagon_patchSrch_if, %function\nhexagon_patchSrch_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1088]\n\tbr x16\n"
	".global hexagon_patchWarpSrch\n.type hexagon_patchWarpSrch, %function\nhexagon_patchWarpSrch:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1096]\n\tbr x16\n"
	".global hexagon_patchWarpSrch_if\n.type hexagon_patchWarpSrch_if, %function\nhexagon_patchWarpSrch_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1104]\n\tbr x16\n"
	".global hexagon_pyr2x2\n.type hexagon_pyr2x2, %function\nhexagon_pyr2x2:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1112]\n\tbr x16\n"
	".global hexagon_pyr2x2_if\n.type hexagon_pyr2x2_if, %function\nhexagon_pyr2x2_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1120]\n\tbr x16\n"
	".global hexagon_pyr3x3\n.type hexagon_pyr3x3, %function\nhexagon_pyr3x3:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1128]\n\tbr x16\n"
	".global hexagon_pyr3x3_if\n.type hexagon_pyr3x3_if, %function\nhexagon_pyr3x3_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1136]\n\tbr x16\n"
	".global hexagon_raw10ToRaw8\n.type hexagon_raw10ToRaw8, %function\nhexagon_raw10ToRaw8:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1144]\n\tbr x16\n"
	".global hexagon_raw10ToRaw8_if\n.type hexagon_raw10ToRaw8_if, %function\nhexagon_raw10ToRaw8_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1152]\n\tbr x16\n"
	".global HexagonRPCMemAlloc\n.type HexagonRPCMemAlloc, %function\nHexagonRPCMemAlloc:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1160]\n\tbr x16\n"
	".global HexagonRPCMemDeinit\n.type HexagonRPCMemDeinit, %function\nHexagonRPCMemDeinit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1168]\n\tbr x16\n"
	".global HexagonRPCMemFree\n.type HexagonRPCMemFree, %function\nHexagonRPCMemFree:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1176]\n\tbr x16\n"
	".global HexagonRPCMemInit\n.type HexagonRPCMemInit, %function\nHexagonRPCMemInit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1184]\n\tbr x16\n"
	".global hexagon_rpcMemTest\n.type hexagon_rpcMemTest, %function\nhexagon_rpcMemTest:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1192]\n\tbr x16\n"
	".global hexagon_rpcMemTest_if\n.type hexagon_rpcMemTest_if, %function\nhexagon_rpcMemTest_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1200]\n\tbr x16\n"
	".global HexagonRPCMemToFD\n.type HexagonRPCMemToFD, %function\nHexagonRPCMemToFD:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1208]\n\tbr x16\n"
	".global HexagonRPCPersistentMemMap\n.type HexagonRPCPersistentMemMap, %function\nHexagonRPCPersistentMemMap:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1216]\n\tbr x16\n"
	".global HexagonRPCPersistentMemUnmap\n.type HexagonRPCPersistentMemUnmap, %function\nHexagonRPCPersistentMemUnmap:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1224]\n\tbr x16\n"
	".global hexagon_setDspPriority\n.type hexagon_setDspPriority, %function\nhexagon_setDspPriority:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1232]\n\tbr x16\n"
	".global hexagon_setDspPriority_if\n.type hexagon_setDspPriority_if, %function\nhexagon_setDspPriority_if:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1240]\n\tbr x16\n"
	".global hexagon_shutdown\n.type hexagon_shutdown, %function\nhexagon_shutdown:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1248]\n\tbr x16\n"
	".global hexagon_skel_handle_invoke\n.type hexagon_skel_handle_invoke, %function\nhexagon_skel_handle_invoke:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1256]\n\tbr x16\n"
	".global HexagonVersionCheck\n.type HexagonVersionCheck, %function\nHexagonVersionCheck:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1264]\n\tbr x16\n"
	".global rpcmem_alloc\n.type rpcmem_alloc, %function\nrpcmem_alloc:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1272]\n\tbr x16\n"
	".global rpcmem_alloc_internal\n.type rpcmem_alloc_internal, %function\nrpcmem_alloc_internal:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1280]\n\tbr x16\n"
	".global rpcmem_deinit\n.type rpcmem_deinit, %function\nrpcmem_deinit:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1288]\n\tbr x16\n"
	".global rpcmem_free\n.type rpcmem_free, %function\nrpcmem_free:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1296]\n\tbr x16\n"
	".global rpcmem_free_internal\n.type rpcmem_free_internal, %function\nrpcmem_free_internal:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1304]\n\tbr x16\n"
	".global rpcmem_init\n.type rpcmem_init, %function\nrpcmem_init:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1312]\n\tbr x16\n"
	".global rpcmem_to_fd\n.type rpcmem_to_fd, %function\nrpcmem_to_fd:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1320]\n\tbr x16\n"
	".global rpcmem_to_fd_internal\n.type rpcmem_to_fd_internal, %function\nrpcmem_to_fd_internal:\n\tadrp x16, q1h_fwd\n\tadd x16, x16, :lo12:q1h_fwd\n\tldr x16, [x16, #1328]\n\tbr x16\n"
);

static void missing_call(const char *name, int *seen)
{
	if (!*seen && (*seen = 1)) /* a race logs twice at worst */
		fprintf(stderr, "q1hexagon: %s called (not in the Quest 1's library): 0 returned\n", name);
}
#define MISSING(n) EXPORT long n(void) { static int seen; missing_call(#n, &seen); return 0; }
MISSING(HexagonBackend)
MISSING(HexagonCornerHarrisEdgeIndexedSlices)
MISSING(HexagonCornerHarrisEdgeIndexedSlicesAsync)
MISSING(HexagonEnableUnsignedPD)
MISSING(HexagonExecutorBackend)
MISSING(HexagonMemMap)
MISSING(HexagonMemMgr)
MISSING(HexagonMemUnmap)
MISSING(HexagonOrb2XDescriptorsAsync)
MISSING(HexagonOrbDeinit)
MISSING(HexagonOrbDescriptorsAsync)
MISSING(HexagonOrbInit)
MISSING(HexagonPatchDeinit)
MISSING(HexagonPatchInit)
MISSING(HexagonPatchLineSearch)
MISSING(HexagonPatchSearch)
MISSING(HexagonPatchWarpSearch)
MISSING(HexagonPyramid2x2)
MISSING(HexagonPyramid3x3)
MISSING(HexagonPyramid3x3Async)
MISSING(HexagonRpcBackend)
MISSING(HexagonRpcMemTest)
MISSING(boltCvp_close)
MISSING(boltCvp_deinitDfs)
MISSING(boltCvp_deinitDfs_if)
MISSING(boltCvp_deinitDs)
MISSING(boltCvp_deinitDs_if)
MISSING(boltCvp_deinitFpx)
MISSING(boltCvp_deinitFpx_if)
MISSING(boltCvp_deinitOf)
MISSING(boltCvp_deinitOf_if)
MISSING(boltCvp_deinitWarper)
MISSING(boltCvp_deinitWarper_if)
MISSING(boltCvp_getABIVersion)
MISSING(boltCvp_getABIVersion_if)
MISSING(boltCvp_getDfsHandleSize)
MISSING(boltCvp_getDfsHandleSize_if)
MISSING(boltCvp_getDsHandleSize)
MISSING(boltCvp_getDsHandleSize_if)
MISSING(boltCvp_getDspVersion)
MISSING(boltCvp_getDspVersion_if)
MISSING(boltCvp_getFpxHandleSize)
MISSING(boltCvp_getFpxHandleSize_if)
MISSING(boltCvp_getOfHandleSize)
MISSING(boltCvp_getOfHandleSize_if)
MISSING(boltCvp_getOutputBuffSize)
MISSING(boltCvp_getOutputBuffSize_if)
MISSING(boltCvp_getRevision)
MISSING(boltCvp_getRevision_if)
MISSING(boltCvp_getWarperHandleSize)
MISSING(boltCvp_getWarperHandleSize_if)
MISSING(boltCvp_init)
MISSING(boltCvp_initDfs)
MISSING(boltCvp_initDfs_if)
MISSING(boltCvp_initDs)
MISSING(boltCvp_initDs_if)
MISSING(boltCvp_initFpx)
MISSING(boltCvp_initFpx_if)
MISSING(boltCvp_initOf)
MISSING(boltCvp_initOf_if)
MISSING(boltCvp_initWarper)
MISSING(boltCvp_initWarper_if)
MISSING(boltCvp_open)
MISSING(boltCvp_setClocks)
MISSING(boltCvp_setClocks_if)
MISSING(boltCvp_shutdown)
MISSING(boltCvp_skel_handle_invoke)
MISSING(boltCvp_syncDfs)
MISSING(boltCvp_syncDfs_if)
MISSING(boltCvp_syncDs)
MISSING(boltCvp_syncDs_if)
MISSING(boltCvp_syncFpx)
MISSING(boltCvp_syncFpx_if)
MISSING(boltCvp_syncOf)
MISSING(boltCvp_syncOf_if)
MISSING(boltCvp_syncWarp)
MISSING(boltCvp_syncWarp_if)
MISSING(boltEva_close)
MISSING(boltEva_getABIVersion)
MISSING(boltEva_getABIVersion_if)
MISSING(boltEva_getDspVersion)
MISSING(boltEva_getDspVersion_if)
MISSING(boltEva_getRevision)
MISSING(boltEva_getRevision_if)
MISSING(boltEva_open)
MISSING(boltEva_pyrCompute)
MISSING(boltEva_pyrCompute_if)
MISSING(boltEva_pyrDeinit)
MISSING(boltEva_pyrDeinit_if)
MISSING(boltEva_pyrInit)
MISSING(boltEva_pyrInit_if)
MISSING(boltEva_pyrRegisterImages)
MISSING(boltEva_pyrRegisterImages_if)
MISSING(boltEva_skel_handle_invoke)
MISSING(dfs_applyGaussianBlur)
MISSING(dfs_applyGaussianBlur_if)
MISSING(dfs_close)
MISSING(dfs_compute)
MISSING(dfs_compute_if)
MISSING(dfs_cvpComputeCoreDisparity)
MISSING(dfs_cvpComputeCoreDisparity_if)
MISSING(dfs_cvpCoreDisparityDeinit)
MISSING(dfs_cvpCoreDisparityDeinit_if)
MISSING(dfs_cvpCoreDisparityInit)
MISSING(dfs_cvpCoreDisparityInit_if)
MISSING(dfs_cvpGetPipelineNumBytes)
MISSING(dfs_cvpGetPipelineNumBytes_if)
MISSING(dfs_cvpGetPreprocessorNumBytes)
MISSING(dfs_cvpGetPreprocessorNumBytes_if)
MISSING(dfs_cvpPreprocessorCompute)
MISSING(dfs_cvpPreprocessorCompute_if)
MISSING(dfs_cvpPreprocessorDeinit)
MISSING(dfs_cvpPreprocessorDeinit_if)
MISSING(dfs_cvpPreprocessorInit)
MISSING(dfs_cvpPreprocessorInit_if)
MISSING(dfs_cvpPreprocessorRegisterMem)
MISSING(dfs_cvpPreprocessorRegisterMem_if)
MISSING(dfs_find_peaks)
MISSING(dfs_find_peaks_if)
MISSING(dfs_getABIVersion)
MISSING(dfs_getABIVersion_if)
MISSING(dfs_getDspVersion)
MISSING(dfs_getDspVersion_if)
MISSING(dfs_getRevision)
MISSING(dfs_getRevision_if)
MISSING(dfs_init)
MISSING(dfs_open)
MISSING(dfs_passthroughMeshDeinit)
MISSING(dfs_passthroughMeshDeinit_if)
MISSING(dfs_passthroughMeshInit)
MISSING(dfs_passthroughMeshInit_if)
MISSING(dfs_passthroughMeshSolve)
MISSING(dfs_passthroughMeshSolve_if)
MISSING(dfs_rotate)
MISSING(dfs_rotate_if)
MISSING(dfs_scanning_pipeline)
MISSING(dfs_scanning_pipeline_if)
MISSING(dfs_shutdown)
MISSING(dfs_skel_handle_invoke)
MISSING(dfs_subpixel_refine_global)
MISSING(dfs_subpixel_refine_global_if)
MISSING(dfs_warp_image_bilinear)
MISSING(dfs_warp_image_bilinear_if)
MISSING(hexagon_computeOrbDesc_HMX_UTIL)
MISSING(hexagon_computeOrbDesc_HVX_UTIL)
MISSING(hexagon_computeOrbDesc_SCALAR_UTIL)
MISSING(hexagon_computeOrbDesc_UTIL)
MISSING(hexagon_dcvsOff)
MISSING(hexagon_dcvsOff_if)
MISSING(hexagon_deinitializePmu)
MISSING(hexagon_deinitializePmu_if)
MISSING(hexagon_gammaCompression_HMX_UTIL)
MISSING(hexagon_gammaCompression_HVX_UTIL)
MISSING(hexagon_gammaCompression_SCALAR_UTIL)
MISSING(hexagon_gammaCompression_UTIL)
MISSING(hexagon_getPmuAndTracesV2)
MISSING(hexagon_getPmuAndTracesV2_if)
MISSING(hexagon_getPmuV2)
MISSING(hexagon_getPmuV2_if)
MISSING(hexagon_givensAbsorb)
MISSING(hexagon_givensAbsorb_if)
MISSING(hexagon_givensRotations)
MISSING(hexagon_givensRotations_if)
MISSING(hexagon_harrisCornerIndexedSlices_HMX_UTIL)
MISSING(hexagon_harrisCornerIndexedSlices_HVX_UTIL)
MISSING(hexagon_harrisCornerIndexedSlices_SCALAR_UTIL)
MISSING(hexagon_harrisCornerIndexedSlices_UTIL)
MISSING(hexagon_initializePmu)
MISSING(hexagon_initializePmu_if)
MISSING(hexagon_nnAddHTASubgraphNode2)
MISSING(hexagon_nnAddHTASubgraphNode2_if)
MISSING(hexagon_nnExecutorchCreateModel2)
MISSING(hexagon_nnExecutorchCreateModel2_if)
MISSING(hexagon_nnExecutorchDestroyModel)
MISSING(hexagon_nnExecutorchDestroyModel_if)
MISSING(hexagon_nnExecutorchGetInputOutputBufferSizes)
MISSING(hexagon_nnExecutorchGetInputOutputBufferSizes_if)
MISSING(hexagon_nnExecutorchRun)
MISSING(hexagon_nnExecutorchRun2)
MISSING(hexagon_nnExecutorchRun2_if)
MISSING(hexagon_nnExecutorchRun3)
MISSING(hexagon_nnExecutorchRun3_if)
MISSING(hexagon_nnExecutorchRun4)
MISSING(hexagon_nnExecutorchRun4_if)
MISSING(hexagon_nnExecutorchRun_if)
MISSING(hexagon_nnExecutorchTestRun)
MISSING(hexagon_nnExecutorchTestRun_if)
MISSING(hexagon_nnFlatbuffersGetInputOutputTensors)
MISSING(hexagon_nnFlatbuffersGetInputOutputTensorsName)
MISSING(hexagon_nnFlatbuffersGetInputOutputTensorsName_if)
MISSING(hexagon_nnFlatbuffersGetInputOutputTensorsQParam)
MISSING(hexagon_nnFlatbuffersGetInputOutputTensorsQParam_if)
MISSING(hexagon_nnFlatbuffersGetInputOutputTensorsSize)
MISSING(hexagon_nnFlatbuffersGetInputOutputTensorsSize_if)
MISSING(hexagon_nnFlatbuffersGetInputOutputTensors_if)
MISSING(hexagon_nnFlatbuffersGetModelName)
MISSING(hexagon_nnFlatbuffersGetModelName_if)
MISSING(hexagon_nnFlatbuffersGetOperators)
MISSING(hexagon_nnFlatbuffersGetOperatorsSize)
MISSING(hexagon_nnFlatbuffersGetOperatorsSize_if)
MISSING(hexagon_nnFlatbuffersGetOperators_if)
MISSING(hexagon_nnFlatbuffersInit2)
MISSING(hexagon_nnFlatbuffersInit2_if)
MISSING(hexagon_nnFlatbuffersInit3)
MISSING(hexagon_nnFlatbuffersInit3_if)
MISSING(hexagon_nnFlatbuffersParseSubgraphPerfInfo)
MISSING(hexagon_nnFlatbuffersParseSubgraphPerfInfo_if)
MISSING(hexagon_nnFlatbuffersResetPerfInfo)
MISSING(hexagon_nnFlatbuffersResetPerfInfo_if)
MISSING(hexagon_nnFlatbuffersRetrieveSubgraphPerfInfo)
MISSING(hexagon_nnFlatbuffersRetrieveSubgraphPerfInfo_if)
MISSING(hexagon_patchSrch_HMX_UTIL)
MISSING(hexagon_patchSrch_HVX_UTIL)
MISSING(hexagon_patchSrch_SCALAR_UTIL)
MISSING(hexagon_patchSrch_UTIL)
MISSING(hexagon_patchWarpSrch_HMX_UTIL)
MISSING(hexagon_patchWarpSrch_HVX_UTIL)
MISSING(hexagon_patchWarpSrch_SCALAR_UTIL)
MISSING(hexagon_patchWarpSrch_UTIL)
MISSING(hexagon_pyr2x2_HMX_UTIL)
MISSING(hexagon_pyr2x2_HVX_UTIL)
MISSING(hexagon_pyr2x2_SCALAR_UTIL)
MISSING(hexagon_pyr2x2_UTIL)
MISSING(hexagon_pyr3x3_HMX_UTIL)
MISSING(hexagon_pyr3x3_HVX_UTIL)
MISSING(hexagon_pyr3x3_SCALAR_UTIL)
MISSING(hexagon_pyr3x3_UTIL)
MISSING(hexagon_raw10ToRaw8_HMX_UTIL)
MISSING(hexagon_raw10ToRaw8_HVX_UTIL)
MISSING(hexagon_raw10ToRaw8_SCALAR_UTIL)
MISSING(hexagon_raw10ToRaw8_UTIL)
MISSING(hexagon_setDspPower)
MISSING(hexagon_setDspPower_if)
MISSING(hexagon_setDspPower_v2)
MISSING(hexagon_setDspPower_v2_if)
MISSING(hexagon_traceDeinit)
MISSING(hexagon_traceDeinitV2)
MISSING(hexagon_traceDeinitV2_if)
MISSING(hexagon_traceDeinit_if)
MISSING(hexagon_traceInit)
MISSING(hexagon_traceInitV2)
MISSING(hexagon_traceInitV2_if)
MISSING(hexagon_traceInit_if)
