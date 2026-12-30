/*
 * arm64 libraries in the place of a game's x86 ones that it can do without: each says "no" the way its own kind does, so that the game goes on without it.
 * build.sh makes a library of each part, by the name that games ask for. Mono takes them before the game's (q1clr.c).
 */
#include "log.h"
#include <stdint.h>

#define NO(name) \
	__declspec(dllexport) intptr_t name(void) \
	{ \
		static int told; \
		if (!told++) \
			say("stand-in: " #name); \
		return 0; \
	}

#if defined(LIB_nfd)
/* nativefiledialog: a window to choose a file. 0 is NFD_ERROR, and the reason is asked for next */
NO(NFD_OpenDialog) NO(NFD_OpenDialogMultiple) NO(NFD_SaveDialog) NO(NFD_PickFolder) NO(NFD_PathSet_GetCount) NO(NFD_PathSet_GetPath) NO(NFD_PathSet_Free)
__declspec(dllexport) const char *NFD_GetError(void) { return "no file dialog on this system"; }

#elif defined(LIB_CUESDK_2015)
/* Corsair's lit keyboards. The handshake gives a structure, and what went wrong is asked for next: 1 is "server not found", as without Corsair's program */
struct details { uint64_t none[4]; };
__declspec(dllexport) struct details CorsairPerformProtocolHandshake(void)
{
	struct details d = {{0}};

	say("stand-in: CorsairPerformProtocolHandshake");
	return d;
}
__declspec(dllexport) int CorsairGetLastError(void) { return 1; }
NO(CorsairGetDeviceCount) NO(CorsairGetDeviceInfo) NO(CorsairGetLedPositions) NO(CorsairGetLedPositionsByDeviceIndex) NO(CorsairReleaseControl)
NO(CorsairRequestControl) NO(CorsairSetLedsColors) NO(CorsairSetLedsColorsAsync)

#elif defined(LIB_LogitechLedEnginesWrapper)
/* Logitech's: 0 is false, as without Logitech's program */
NO(LogiLedInit) NO(LogiLedInitWithName) NO(LogiLedGetConfigOptionNumber) NO(LogiLedGetConfigOptionBool) NO(LogiLedGetConfigOptionColor)
NO(LogiLedGetConfigOptionKeyInput) NO(LogiLedSetConfigOptionLabel) NO(LogiLedSetTargetDevice) NO(LogiLedGetSdkVersion) NO(LogiLedSaveCurrentLighting)
NO(LogiLedSetLighting) NO(LogiLedRestoreLighting) NO(LogiLedFlashLighting) NO(LogiLedPulseLighting) NO(LogiLedStopEffects) NO(LogiLedSetLightingFromBitmap)
NO(LogiLedExcludeKeysFromBitmap) NO(LogiLedSetLightingForKeyWithScanCode) NO(LogiLedSetLightingForKeyWithHidCode) NO(LogiLedSetLightingForKeyWithQuartzCode)
NO(LogiLedSetLightingForKeyWithKeyName) NO(LogiLedSaveLightingForKey) NO(LogiLedRestoreLightingForKey) NO(LogiLedFlashSingleKey) NO(LogiLedPulseSingleKey)
NO(LogiLedStopEffectsOnKey) NO(LogiLedSetLightingForTargetZone) NO(LogiLedShutdown)

#elif defined(LIB_ReLogic_Native)
/* Terraria's window for writing Chinese, Japanese and Korean: not enabled, and it hands no message back */
NO(ImeUi_EnableIme) NO(ImeUi_FinalizeString) NO(ImeUi_GetCandidate) NO(ImeUi_GetCandidateCount) NO(ImeUi_GetCandidatePageSize) NO(ImeUi_GetCandidateSelection)
NO(ImeUi_GetCompositionString) NO(ImeUi_GetPrimaryLanguage) NO(ImeUi_IgnoreHotKey) NO(ImeUi_Initialize) NO(ImeUi_IsEnabled) NO(ImeUi_IsShowCandListWindow)
NO(ImeUi_ProcessMessage) NO(ImeUi_SetCandidateSelection) NO(ImeUi_Uninitialize)

#elif defined(LIB_GNS_wrapper)
/* Terraria's play with others by address, over Valve's GameNetworkingSockets: it does not start */
NO(GNS_Startup) NO(GNS_Shutdown) NO(GNS_Listen) NO(GNS_CloseListen) NO(GNS_ConnectString) NO(GNS_ConnectionEvents) NO(GNS_CloseSocket) NO(GNS_GetSocketAddress)
NO(GNS_Recieve) NO(GNS_SocketSend)

#else
#error which library?
#endif

BOOL WINAPI DllMainCRTStartup(HINSTANCE self, DWORD why, void *x)
{
	return TRUE;
}
