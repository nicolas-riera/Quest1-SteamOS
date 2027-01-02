// quest1_ovr.h: the binary interface of Meta's PC runtime (LibOVR 1.x, 64 and 32 bit) as far as quest1_ovr.c answers it: written from the facts of its
// public interface (field order, numbers), nothing copied. The sizes are held by _Static_assert.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef int32_t ovrResult;
typedef char ovrBool;
typedef struct { int32_t w, h; } ovrSizei;
typedef struct { int32_t x, y, w, h; } ovrRecti;
typedef struct { float x, y; } ovrVector2f;
typedef struct { float x, y, z; } ovrVector3f;
typedef struct { float x, y, z, w; } ovrQuatf;
typedef struct { ovrQuatf q; ovrVector3f p; } ovrPosef;
typedef struct { float up, down, left, right; } ovrFovPort; // tangents, all positive outwards

typedef struct {
	uint32_t flags, minor;
	void (*log)(uintptr_t, int, const char *);
	uintptr_t user;
	uint32_t timeout_ms, pad;
} ovrInitParams;

typedef struct {
	int32_t type;
#if defined(_WIN64) || defined(__LP64__)
	int32_t pad0;
#endif
	char product[64], maker[64];
	int16_t vendor, product_id;
	char serial[24];
	int16_t firmware[2];
	uint32_t hmd_caps, hmd_caps_default, tracking_caps, tracking_caps_default;
	ovrFovPort fov[2], fov_most[2];
	ovrSizei resolution;
	float refresh;
#if defined(_WIN64) || defined(__LP64__)
	int32_t pad1;
#endif
} ovrHmdDesc;

typedef struct {
	ovrPosef pose;
	ovrVector3f turn, move, turn_faster, move_faster; // angular and linear velocity, then their accelerations
	int32_t pad;
	double time;
} ovrPoseStatef;

typedef struct {
	ovrPoseStatef head;
	uint32_t status;
	ovrPoseStatef hand[2];
	uint32_t hand_status[2];
	ovrPosef origin;
} ovrTrackingState;

typedef struct { float hfov, vfov, near_z, far_z; } ovrTrackerDesc;
typedef struct { uint32_t flags; ovrPosef pose, level; int32_t pad; } ovrTrackerPose;

typedef struct {
	double time;
	uint32_t buttons, touches;
	float index[2], grip[2];
	ovrVector2f stick[2];
	uint32_t type;
	float index_plain[2], grip_plain[2]; // 1.7
	ovrVector2f stick_plain[2];
	float index_raw[2], grip_raw[2]; // 1.11
	ovrVector2f stick_raw[2];
} ovrInputState;
#define OVR_INPUT_1_3 offsetof(ovrInputState, index_plain)
#define OVR_INPUT_1_7 offsetof(ovrInputState, index_raw)

typedef struct {
	int32_t type, format, array, width, height, mips, samples;
	ovrBool still;
	uint32_t misc, bind;
} ovrTextureSwapChainDesc;
typedef struct { int32_t format, width, height; uint32_t misc; } ovrMirrorTextureDesc;

typedef struct { int32_t eye; ovrFovPort fov; ovrRecti view; ovrVector2f pixels; ovrVector3f from_head; } ovrEyeRenderDesc;  // before 1.17
typedef struct { int32_t eye; ovrFovPort fov; ovrRecti view; ovrVector2f pixels; ovrPosef from_head; } ovrEyeRenderDesc2;

typedef struct { int32_t type; uint32_t flags; } ovrLayerHeader;
// what follows the header of an "eye fov" layer. Later versions have 128 bytes kept free between the two: quest1_ovr.c looks where its own textures are
typedef struct {
	struct chain *texture[2];
	ovrRecti view[2];
	ovrFovPort fov[2];
	ovrPosef pose[2];
	double sensor_time;
} ovrEyeFovBody;
typedef struct {
	struct chain *texture[2];
	ovrRecti view[2];
	ovrPosef pose[2];
	float matrix[2][16];
	double sensor_time;
} ovrEyeMatrixBody;

typedef struct { struct chain *texture; ovrRecti view; ovrPosef centre; ovrVector2f size; } ovrQuadBody; // a flat picture in the room: a menu
typedef struct { int32_t rate, size, least_queued, least, most, best; } ovrTouchHapticsDesc;
typedef struct { const void *samples; int32_t count, mode; } ovrHapticsBuffer;
typedef struct { int32_t space, queued; } ovrHapticsPlaybackState;
typedef struct { ovrResult result; char text[512]; } ovrErrorInfo;
typedef struct { ovrBool triggering; float distance; ovrVector3f point, normal; } ovrBoundaryTestResult;

#if defined(_WIN64) || defined(__LP64__)
#define BITS(a, b) (a)
#else
#define BITS(a, b) (b)
#endif
_Static_assert(sizeof(ovrInitParams) == BITS(32, 24), "");
_Static_assert(sizeof(ovrHmdDesc) == BITS(264, 256), "");
_Static_assert(sizeof(ovrPoseStatef) == 88 && offsetof(ovrPoseStatef, time) == 80, "");
_Static_assert(sizeof(ovrTrackingState) == 312 && offsetof(ovrTrackingState, hand) == 96, "");
_Static_assert(sizeof(ovrTrackerPose) == 64, "");
_Static_assert(OVR_INPUT_1_3 == 52 && OVR_INPUT_1_7 == 84, "");
_Static_assert(sizeof(ovrTextureSwapChainDesc) == 40, "");
_Static_assert(sizeof(ovrEyeRenderDesc) == 56 && sizeof(ovrEyeRenderDesc2) == 72, "");
_Static_assert(sizeof(ovrQuadBody) == BITS(64, 56), "");
_Static_assert(sizeof(ovrEyeFovBody) == BITS(144, 136) && sizeof(ovrEyeMatrixBody) == BITS(240, 232), "");

enum {
	ovrSuccess = 0, ovrSuccess_NotVisible = 1000, ovrSuccess_BoundaryInvalid = 1001, ovrSuccess_DeviceUnavailable = 1002,
	ovrError_InvalidSession = -1002, ovrError_NotInitialized = -1004, ovrError_InvalidParameter = -1005, ovrError_ServiceError = -1006,
	ovrError_NoHmd = -1007, ovrError_Unsupported = -1009, ovrError_InvalidOperation = -1015, ovrError_Initialize = -3000,
	ovrError_TextureSwapChainFull = -6001, ovrError_TextureSwapChainInvalid = -6002, ovrError_RuntimeException = -7000,
};
enum { ovrLayer_Off = 0, ovrLayer_EyeFov = 1, ovrLayer_EyeFovDepth = 2, ovrLayer_Quad = 3, ovrLayer_EyeMatrix = 5, ovrLayerFlag_BottomLeft = 2, ovrLayerFlag_OnHead = 4 };
enum { ovrTouch_Left = 1, ovrTouch_Right = 2 };
enum { ovrStatus_There = 0xf }; // turned and placed, both followed (1, 2) and to be believed (4, 8): later games show no hand without the last two
