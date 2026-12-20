// Quest1-SteamOS shim (constellation/NOTICE.md): the part of Monado's xrt_frame blobwatch reads, an 8-bit image
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "../xrt/xrt_defines.h"

struct xrt_frame
{
	uint32_t width, height;
	size_t stride;
	uint8_t *data;
};
