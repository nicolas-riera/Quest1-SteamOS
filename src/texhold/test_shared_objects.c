/* shared_objects.h on what vrcompositor 2.19.3 deletes. */
#include "shared_objects.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		int ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

int main(void)
{
	char texture[TEXTURE_SIZE] = {0};
	int32_t refs = 0;
	/* 2ded44: mov x1, #0xf0; bl operator delete(void*, unsigned long); mov x21, #0x58d1; mov x23, #0xaaaaaaaaaaaaaaaa */
	uint32_t release[] = {0xd2801e01, 0x97f5bbd6, 0xd28b1a35, 0xb201f3f7};
	/* 2dec64: mov x1, #0xf0; bl operator delete; mov x0, x21 (a texture of a set, deleted with it) */
	uint32_t set[] = {0xd2801e01, 0x97f5bc0e, 0xaa1503e0, 0x97f5c234};

	CHECK("the last reference's delete", texture_release(release + 2, texture, 240));
	CHECK("another delete of the same size", !texture_release(set + 2, texture, 240));
	CHECK("another size", !texture_release(release + 2, texture, 232));
	refs = 1;
	memcpy(texture + TEXTURE_REFS, &refs, sizeof(refs));
	CHECK("a layout where the count is elsewhere", !texture_release(release + 2, texture, 240));

	CHECK("a shared resource", shared_class("24CSharedResourceBaseLinux") == KEPT_RESOURCE);
	CHECK("a shared image", shared_class("17CSharedImageLinux") == KEPT_RESOURCE);
	CHECK("its state", shared_class("St23_Sp_counted_ptr_inplaceIN24CSharedResourceBaseLinux19CSharedResourceDataE"
	                                "SaIS1_ELN9__gnu_cxx12_Lock_policyE2EE") == KEPT_STATE);
	CHECK("its entry in the table", shared_class("St23_Sp_counted_ptr_inplaceI20CSharedResourceEntrySaIS0_ELN9__gnu_cxx12_"
	                                             "Lock_policyE2EE") == KEPT_STATE);
	CHECK("a handler of messages about them", shared_class("N17CConnectionThread24FunctionMessageHandler_tI26CVRCompositor"
	                                                       "ClientContext13CVRCompositor34CVRMsg_CompositorRefSharedResource"
	                                                       "42CVRMsg_CompositorRefSharedResourceResponseEE") == KEPT_NO);
	CHECK("another class", shared_class("N16VulkanVRRenderer12GPUSemaphoreE") == KEPT_NO);
	return failed != 0;
}
