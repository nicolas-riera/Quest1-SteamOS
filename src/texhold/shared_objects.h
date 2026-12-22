// Which of the objects vrcompositor deletes are kept for a while (texhold.c). Tested by test_shared_objects.c.
#ifndef SHARED_OBJECTS_H
#define SHARED_OBJECTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TEXTURE_SIZE 0xf0  //!< a texture: its operator delete's size argument (vrcompositor 2.19.3)
#define TEXTURE_REFS 0xd8  //!< the reference count in it, an int
#define INSN_MOV_X1_SIZE (0xd2800001u | TEXTURE_SIZE << 5) //!< mov x1, #240
#define INSN_MOV_X21_MAGIC 0xd28b1a35u //!< mov x21, #0x58d1: starts the constant that divides by 392, the elements of the
                                       //!< list the renderer then looks for the texture in

#define RESOURCE_FD 0x40   //!< the file descriptor in a CSharedResourceBaseLinux, an int (its method 7 returns a dup)
#define RESOURCE_NAME 0x60 //!< its name, a char pointer, printed when that dup fails

enum kept { KEPT_NO, KEPT_TEXTURE, KEPT_RESOURCE, KEPT_STATE };

//! Whether the operator delete(p, size) that returns to ra is the renderer's ReleaseTexture deleting texture p: `mov x1,
//! #240; bl operator delete; mov x21, #0x58d1`, and no reference left. 240-byte objects deleted elsewhere are not.
static inline bool texture_release(const uint32_t *ra, const void *p, size_t size)
{
	if (size != TEXTURE_SIZE || ra[-2] != INSN_MOV_X1_SIZE || ra[0] != INSN_MOV_X21_MAGIC)
		return false;
	int32_t refs;
	memcpy(&refs, (const char *)p + TEXTURE_REFS, sizeof(refs));
	return refs == 0;
}

//! What an object of this class is (its RTTI name, as its last destructor left it: the base class's).
static inline enum kept shared_class(const char *name)
{
	static const char *const resources[] = {"24CSharedResourceBaseLinux", "17CSharedImageLinux", "18CSharedBufferLinux",
	                                        "21CSharedSemaphoreLinux"};
	for (unsigned i = 0; i < sizeof(resources) / sizeof(*resources); i++)
		if (!strcmp(name, resources[i]))
			return KEPT_RESOURCE;
	static const char *const states[] = {"St23_Sp_counted_ptr_inplaceIN24CSharedResourceBaseLinux19CSharedResourceData",
	                                     "St23_Sp_counted_ptr_inplaceI20CSharedResourceEntry"};
	for (unsigned i = 0; i < sizeof(states) / sizeof(*states); i++)
		if (!strncmp(name, states[i], strlen(states[i])))
			return KEPT_STATE;
	return KEPT_NO; // a message handler has some of these names among its template arguments
}

#endif
