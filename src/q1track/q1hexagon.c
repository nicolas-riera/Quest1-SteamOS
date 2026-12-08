/*
 * q1hexagon: the libhexagon.so of the v72 engine in trackingservice (docs/hand-tracking.md, section 17). A bionic
 * library, built like q1engines (build.sh); q1engines gives its directory to the v72 engine alone
 * (BOLT_HEXAGON_LIBRARY_PATH, see getenv there). The Quest 1's engine keeps Meta's libhexagon.so as it is.
 *
 * libhexagon.so is the ARM side of Meta's DSP code (FastRPC stubs; the DSP side is the ADSP's libhexagon_skel.so). The
 * v72 engine's boltlib was built for the Quest 2's, interface version 98; the Quest 1's is 97, and its DSP side cannot
 * be replaced. Compared stub by stub (2026-12-08; method numbers differ, arguments mostly not):
 * - this library depends on Meta's (and on libadsprpc_system.so, as Meta's does): boltlib looks every name up through
 *   this library's handle, so a function that is the same in both versions is found in Meta's, called as it is;
 * - the session: Meta's hexagon_init closes the open session and opens a new one, which would drop what the Quest 1's
 *   engine (the head) has on the DSP; the v72 engine uses the session that is open, and never closes it;
 * - the version: 98 is reported where Meta's says 97;
 * - what the Quest 1's DSP has no counterpart for (the CVP and EVA blocks: dfs_*, boltCvp_*, boltEva_*; the image
 *   kernels whose structures changed size between the versions; HTA) fails with -1, except the calls boltlib needs to
 *   succeed at its start (the blocks' init, shutdown and revision) and power or profiling hints (0);
 * - model creation is translated where the outputs differ.
 * Each function of this file logs its first call.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))

static void *meta(const char *name)
{
	static void *lib;
	if (!lib)
		lib = dlopen("libhexagon.so", RTLD_NOW | RTLD_NOLOAD);
	if (!lib)
		lib = dlopen("libhexagon.so", RTLD_NOW);
	void *f = lib ? dlsym(lib, name) : NULL;
	if (!f)
		fprintf(stderr, "q1hexagon: %s not in Meta's library\n", name);
	return f;
}
#define META(type, name) ((type)meta(name))

static void first(const char *name, int *seen, long rc)
{
	if (!*seen && (*seen = 1)) /* a race logs twice at worst */
		fprintf(stderr, "q1hexagon: %s -> %ld (first call)\n", name, rc);
}
#define LOGGED(name, rc) do { static int seen_; first(name, &seen_, (long)(rc)); } while (0)

/* --- the session --- */
EXPORT int hexagon_init(void)
{
	char rev[64];
	int (*getrev)(char *, int) = META(int (*)(char *, int), "hexagon_getRevision_if");
	int rc = getrev ? getrev(rev, sizeof(rev)) : -1;
	if (rc != 0) { /* no session open yet (the head's engine has not started its own): open it */
		int (*init)(void) = META(int (*)(void), "hexagon_init");
		rc = init ? init() : -1;
		LOGGED("hexagon_init (opened)", rc);
		return rc;
	}
	LOGGED("hexagon_init (the open session kept)", 0);
	return 0;
}
EXPORT int hexagon_shutdown(void)
{
	LOGGED("hexagon_shutdown (the session left open)", 0);
	return 0;
}

/* --- the version --- */
EXPORT int hexagon_getABIVersion_if(int *v)
{
	int (*f)(int *) = META(int (*)(int *), "hexagon_getABIVersion_if");
	int rc = f ? f(v) : -1;
	if (rc == 0 && v && *v == 97)
		*v = 98;
	LOGGED("hexagon_getABIVersion_if (97 given as 98)", rc);
	return rc;
}

/* --- the CVP blocks boltlib starts unconditionally --- */
EXPORT int dfs_init(void) { LOGGED("dfs_init", 0); return 0; }
EXPORT int dfs_shutdown(void) { LOGGED("dfs_shutdown", 0); return 0; }
EXPORT int boltCvp_init(void) { LOGGED("boltCvp_init", 0); return 0; }
EXPORT int boltCvp_shutdown(void) { LOGGED("boltCvp_shutdown", 0); return 0; }
static int revision(char *buf, int len)
{
	int (*f)(char *, int) = META(int (*)(char *, int), "hexagon_getRevision_if");
	return f ? f(buf, len) : -1;
}
EXPORT int dfs_getRevision_if(char *buf, int len) { int rc = revision(buf, len); LOGGED("dfs_getRevision_if", rc); return rc; }
EXPORT int boltCvp_getRevision_if(char *buf, int len) { int rc = revision(buf, len); LOGGED("boltCvp_getRevision_if", rc); return rc; }

/* --- model creation: version 98 returns more words (meaning unknown, zeroed) --- */
EXPORT int hexagon_nnExecutorchCreateModel_if(const void *buf, unsigned len, unsigned *o0, unsigned *o1, unsigned *o2)
{
	int (*f)(const void *, unsigned, unsigned *) = META(int (*)(const void *, unsigned, unsigned *),
	                                                    "hexagon_nnExecutorchCreateModel_if");
	int rc = f ? f(buf, len, o0) : -1;
	if (o1)
		*o1 = 0;
	if (o2)
		*o2 = 0;
	LOGGED("hexagon_nnExecutorchCreateModel_if", rc);
	return rc;
}
EXPORT int hexagon_nnExecutorchCreateModel2_if(const void *buf, unsigned len, unsigned *o0, unsigned *o1, unsigned *o2,
                                               unsigned *o3)
{
	int rc = hexagon_nnExecutorchCreateModel_if(buf, len, o0, o1, o2);
	if (o3)
		*o3 = 0;
	LOGGED("hexagon_nnExecutorchCreateModel2_if", rc);
	return rc;
}
/* version 98: (buf, len, p, name, guid, out); version 97: (buf, len, guid, out, p, name), the same fields */
EXPORT int hexagon_nnFlatbuffersInit2_if(const void *buf, unsigned len, unsigned p, const char *name,
                                         const unsigned char *guid, unsigned *out)
{
	int (*f)(const void *, unsigned, const unsigned char *, unsigned *, unsigned, const char *) =
		META(int (*)(const void *, unsigned, const unsigned char *, unsigned *, unsigned, const char *),
		     "hexagon_nnFlatbuffersInit_if");
	int rc = f ? f(buf, len, guid, out, p, name) : -1;
	LOGGED("hexagon_nnFlatbuffersInit2_if", rc);
	return rc;
}

/* --- hints and profiling: nothing to do on the Quest 1 --- */
#define ZERO(n) EXPORT long n(void) { LOGGED(#n, 0); return 0; }
ZERO(HexagonEnableUnsignedPD)
ZERO(hexagon_dcvsOff)
ZERO(hexagon_dcvsOff_if)
ZERO(hexagon_deinitializePmu)
ZERO(hexagon_deinitializePmu_if)
ZERO(hexagon_getPmuAndTracesV2)
ZERO(hexagon_getPmuAndTracesV2_if)
ZERO(hexagon_getPmuV2)
ZERO(hexagon_getPmuV2_if)
ZERO(hexagon_initializePmu)
ZERO(hexagon_initializePmu_if)
ZERO(hexagon_setDspPower)
ZERO(hexagon_setDspPower_if)
ZERO(hexagon_setDspPower_v2)
ZERO(hexagon_setDspPower_v2_if)
ZERO(hexagon_traceDeinit)
ZERO(hexagon_traceDeinitV2)
ZERO(hexagon_traceDeinitV2_if)
ZERO(hexagon_traceDeinit_if)
ZERO(hexagon_traceInit)
ZERO(hexagon_traceInitV2)
ZERO(hexagon_traceInitV2_if)
ZERO(hexagon_traceInit_if)

/* --- no counterpart on the Quest 1's DSP --- */
#define FAIL(n) EXPORT long n(void) { LOGGED(#n, -1); return -1; }
FAIL(HexagonBackend)
FAIL(HexagonCornerHarrisEdgeIndexedSlices)
FAIL(HexagonCornerHarrisEdgeIndexedSlicesAsync)
FAIL(HexagonExecutorBackend)
FAIL(HexagonMemMap)
FAIL(HexagonMemMgr)
FAIL(HexagonMemUnmap)
FAIL(HexagonOrb2XDescriptorsAsync)
FAIL(HexagonOrbDeinit)
FAIL(HexagonOrbDescriptorsAsync)
FAIL(HexagonOrbInit)
FAIL(HexagonPatchDeinit)
FAIL(HexagonPatchInit)
FAIL(HexagonPatchLineSearch)
FAIL(HexagonPatchSearch)
FAIL(HexagonPatchWarpSearch)
FAIL(HexagonPyramid2x2)
FAIL(HexagonPyramid3x3)
FAIL(HexagonPyramid3x3Async)
FAIL(HexagonRpcBackend)
FAIL(HexagonRpcMemTest)
FAIL(boltCvp_close)
FAIL(boltCvp_deinitDfs)
FAIL(boltCvp_deinitDfs_if)
FAIL(boltCvp_deinitDs)
FAIL(boltCvp_deinitDs_if)
FAIL(boltCvp_deinitFpx)
FAIL(boltCvp_deinitFpx_if)
FAIL(boltCvp_deinitOf)
FAIL(boltCvp_deinitOf_if)
FAIL(boltCvp_deinitWarper)
FAIL(boltCvp_deinitWarper_if)
FAIL(boltCvp_getABIVersion)
FAIL(boltCvp_getDfsHandleSize)
FAIL(boltCvp_getDfsHandleSize_if)
FAIL(boltCvp_getDsHandleSize)
FAIL(boltCvp_getDsHandleSize_if)
FAIL(boltCvp_getDspVersion)
FAIL(boltCvp_getDspVersion_if)
FAIL(boltCvp_getFpxHandleSize)
FAIL(boltCvp_getFpxHandleSize_if)
FAIL(boltCvp_getOfHandleSize)
FAIL(boltCvp_getOfHandleSize_if)
FAIL(boltCvp_getOutputBuffSize)
FAIL(boltCvp_getOutputBuffSize_if)
FAIL(boltCvp_getRevision)
FAIL(boltCvp_getWarperHandleSize)
FAIL(boltCvp_getWarperHandleSize_if)
FAIL(boltCvp_initDfs)
FAIL(boltCvp_initDfs_if)
FAIL(boltCvp_initDs)
FAIL(boltCvp_initDs_if)
FAIL(boltCvp_initFpx)
FAIL(boltCvp_initFpx_if)
FAIL(boltCvp_initOf)
FAIL(boltCvp_initOf_if)
FAIL(boltCvp_initWarper)
FAIL(boltCvp_initWarper_if)
FAIL(boltCvp_open)
FAIL(boltCvp_setClocks)
FAIL(boltCvp_setClocks_if)
FAIL(boltCvp_skel_handle_invoke)
FAIL(boltCvp_syncDfs)
FAIL(boltCvp_syncDfs_if)
FAIL(boltCvp_syncDs)
FAIL(boltCvp_syncDs_if)
FAIL(boltCvp_syncFpx)
FAIL(boltCvp_syncFpx_if)
FAIL(boltCvp_syncOf)
FAIL(boltCvp_syncOf_if)
FAIL(boltCvp_syncWarp)
FAIL(boltCvp_syncWarp_if)
FAIL(boltEva_close)
FAIL(boltEva_getABIVersion)
FAIL(boltEva_getABIVersion_if)
FAIL(boltEva_getDspVersion)
FAIL(boltEva_getDspVersion_if)
FAIL(boltEva_getRevision)
FAIL(boltEva_getRevision_if)
FAIL(boltEva_open)
FAIL(boltEva_pyrCompute)
FAIL(boltEva_pyrCompute_if)
FAIL(boltEva_pyrDeinit)
FAIL(boltEva_pyrDeinit_if)
FAIL(boltEva_pyrInit)
FAIL(boltEva_pyrInit_if)
FAIL(boltEva_pyrRegisterImages)
FAIL(boltEva_pyrRegisterImages_if)
FAIL(boltEva_skel_handle_invoke)
FAIL(dfs_applyGaussianBlur)
FAIL(dfs_applyGaussianBlur_if)
FAIL(dfs_close)
FAIL(dfs_compute)
FAIL(dfs_compute_if)
FAIL(dfs_cvpComputeCoreDisparity)
FAIL(dfs_cvpComputeCoreDisparity_if)
FAIL(dfs_cvpCoreDisparityDeinit)
FAIL(dfs_cvpCoreDisparityDeinit_if)
FAIL(dfs_cvpCoreDisparityInit)
FAIL(dfs_cvpCoreDisparityInit_if)
FAIL(dfs_cvpGetPipelineNumBytes)
FAIL(dfs_cvpGetPipelineNumBytes_if)
FAIL(dfs_cvpGetPreprocessorNumBytes)
FAIL(dfs_cvpGetPreprocessorNumBytes_if)
FAIL(dfs_cvpPreprocessorCompute)
FAIL(dfs_cvpPreprocessorCompute_if)
FAIL(dfs_cvpPreprocessorDeinit)
FAIL(dfs_cvpPreprocessorDeinit_if)
FAIL(dfs_cvpPreprocessorInit)
FAIL(dfs_cvpPreprocessorInit_if)
FAIL(dfs_cvpPreprocessorRegisterMem)
FAIL(dfs_cvpPreprocessorRegisterMem_if)
FAIL(dfs_find_peaks)
FAIL(dfs_find_peaks_if)
FAIL(dfs_getABIVersion)
FAIL(dfs_getDspVersion)
FAIL(dfs_getDspVersion_if)
FAIL(dfs_getRevision)
FAIL(dfs_open)
FAIL(dfs_passthroughMeshDeinit)
FAIL(dfs_passthroughMeshDeinit_if)
FAIL(dfs_passthroughMeshInit)
FAIL(dfs_passthroughMeshInit_if)
FAIL(dfs_passthroughMeshSolve)
FAIL(dfs_passthroughMeshSolve_if)
FAIL(dfs_rotate)
FAIL(dfs_rotate_if)
FAIL(dfs_scanning_pipeline)
FAIL(dfs_scanning_pipeline_if)
FAIL(dfs_skel_handle_invoke)
FAIL(dfs_subpixel_refine_global)
FAIL(dfs_subpixel_refine_global_if)
FAIL(dfs_warp_image_bilinear)
FAIL(dfs_warp_image_bilinear_if)
FAIL(hexagon_computeOrbDesc)
FAIL(hexagon_computeOrbDesc_HMX_UTIL)
FAIL(hexagon_computeOrbDesc_HVX_UTIL)
FAIL(hexagon_computeOrbDesc_SCALAR_UTIL)
FAIL(hexagon_computeOrbDesc_UTIL)
FAIL(hexagon_computeOrbDesc_if)
FAIL(hexagon_gammaCompression)
FAIL(hexagon_gammaCompression_HMX_UTIL)
FAIL(hexagon_gammaCompression_HVX_UTIL)
FAIL(hexagon_gammaCompression_SCALAR_UTIL)
FAIL(hexagon_gammaCompression_UTIL)
FAIL(hexagon_gammaCompression_if)
FAIL(hexagon_givensAbsorb)
FAIL(hexagon_givensAbsorb_if)
FAIL(hexagon_givensRotations)
FAIL(hexagon_givensRotations_if)
FAIL(hexagon_harrisCornerIndexedSlices)
FAIL(hexagon_harrisCornerIndexedSlices_HMX_UTIL)
FAIL(hexagon_harrisCornerIndexedSlices_HVX_UTIL)
FAIL(hexagon_harrisCornerIndexedSlices_SCALAR_UTIL)
FAIL(hexagon_harrisCornerIndexedSlices_UTIL)
FAIL(hexagon_harrisCornerIndexedSlices_if)
FAIL(hexagon_lineSrch)
FAIL(hexagon_lineSrch_if)
FAIL(hexagon_nnAddHTASubgraphNode2)
FAIL(hexagon_nnAddHTASubgraphNode2_if)
FAIL(hexagon_nnExecutorchCreateModel2)
FAIL(hexagon_nnExecutorchDestroyModel)
FAIL(hexagon_nnExecutorchDestroyModel_if)
FAIL(hexagon_nnExecutorchGetInputOutputBufferSizes)
FAIL(hexagon_nnExecutorchGetInputOutputBufferSizes_if)
FAIL(hexagon_nnExecutorchRun)
FAIL(hexagon_nnExecutorchRun2)
FAIL(hexagon_nnExecutorchRun2_if)
FAIL(hexagon_nnExecutorchRun3)
FAIL(hexagon_nnExecutorchRun3_if)
FAIL(hexagon_nnExecutorchRun4)
FAIL(hexagon_nnExecutorchRun4_if)
FAIL(hexagon_nnExecutorchRun_if)
FAIL(hexagon_nnExecutorchTestRun)
FAIL(hexagon_nnExecutorchTestRun_if)
FAIL(hexagon_nnFlatbuffersGetInputOutputTensors)
FAIL(hexagon_nnFlatbuffersGetInputOutputTensorsName)
FAIL(hexagon_nnFlatbuffersGetInputOutputTensorsName_if)
FAIL(hexagon_nnFlatbuffersGetInputOutputTensorsQParam)
FAIL(hexagon_nnFlatbuffersGetInputOutputTensorsQParam_if)
FAIL(hexagon_nnFlatbuffersGetInputOutputTensorsSize)
FAIL(hexagon_nnFlatbuffersGetInputOutputTensorsSize_if)
FAIL(hexagon_nnFlatbuffersGetInputOutputTensors_if)
FAIL(hexagon_nnFlatbuffersGetModelName)
FAIL(hexagon_nnFlatbuffersGetModelName_if)
FAIL(hexagon_nnFlatbuffersGetOperators)
FAIL(hexagon_nnFlatbuffersGetOperatorsSize)
FAIL(hexagon_nnFlatbuffersGetOperatorsSize_if)
FAIL(hexagon_nnFlatbuffersGetOperators_if)
FAIL(hexagon_nnFlatbuffersGetPerfInfo)
FAIL(hexagon_nnFlatbuffersGetPerfInfo_if)
FAIL(hexagon_nnFlatbuffersInit2)
FAIL(hexagon_nnFlatbuffersInit3)
FAIL(hexagon_nnFlatbuffersInit3_if)
FAIL(hexagon_nnFlatbuffersParseSubgraphPerfInfo)
FAIL(hexagon_nnFlatbuffersParseSubgraphPerfInfo_if)
FAIL(hexagon_nnFlatbuffersResetPerfInfo)
FAIL(hexagon_nnFlatbuffersResetPerfInfo_if)
FAIL(hexagon_nnFlatbuffersRetrieveSubgraphPerfInfo)
FAIL(hexagon_nnFlatbuffersRetrieveSubgraphPerfInfo_if)
FAIL(hexagon_nnGetPerfInfo)
FAIL(hexagon_nnGetPerfInfo_if)
FAIL(hexagon_patchSrch)
FAIL(hexagon_patchSrch_HMX_UTIL)
FAIL(hexagon_patchSrch_HVX_UTIL)
FAIL(hexagon_patchSrch_SCALAR_UTIL)
FAIL(hexagon_patchSrch_UTIL)
FAIL(hexagon_patchSrch_if)
FAIL(hexagon_patchWarpSrch)
FAIL(hexagon_patchWarpSrch_HMX_UTIL)
FAIL(hexagon_patchWarpSrch_HVX_UTIL)
FAIL(hexagon_patchWarpSrch_SCALAR_UTIL)
FAIL(hexagon_patchWarpSrch_UTIL)
FAIL(hexagon_patchWarpSrch_if)
FAIL(hexagon_pyr2x2)
FAIL(hexagon_pyr2x2_HMX_UTIL)
FAIL(hexagon_pyr2x2_HVX_UTIL)
FAIL(hexagon_pyr2x2_SCALAR_UTIL)
FAIL(hexagon_pyr2x2_UTIL)
FAIL(hexagon_pyr2x2_if)
FAIL(hexagon_pyr3x3)
FAIL(hexagon_pyr3x3_HMX_UTIL)
FAIL(hexagon_pyr3x3_HVX_UTIL)
FAIL(hexagon_pyr3x3_SCALAR_UTIL)
FAIL(hexagon_pyr3x3_UTIL)
FAIL(hexagon_pyr3x3_if)
FAIL(hexagon_raw10ToRaw8)
FAIL(hexagon_raw10ToRaw8_HMX_UTIL)
FAIL(hexagon_raw10ToRaw8_HVX_UTIL)
FAIL(hexagon_raw10ToRaw8_SCALAR_UTIL)
FAIL(hexagon_raw10ToRaw8_UTIL)
FAIL(hexagon_raw10ToRaw8_if)
