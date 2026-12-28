// quest1_vkshim_bc.h: the shim's stage that gives a program BC textures (quest1_vkshim_bc.c).
#ifndef QUEST1_VKSHIM_BC_H
#define QUEST1_VKSHIM_BC_H
#include <stdbool.h>
#include <vulkan/vulkan.h>

bool q1_bc_on(void); //!< QUEST1_VKSHIM_BC=1
//! Our function in place of `next`, or `next`.
PFN_vkVoidFunction q1_bc_proc(const char *name, PFN_vkVoidFunction next);
void q1_bc_device(VkPhysicalDevice pd, VkDevice d, PFN_vkGetInstanceProcAddr gipa, VkInstance in, PFN_vkGetDeviceProcAddr gdpa);
void q1_bc_device_destroyed(VkDevice d); //!< before the driver destroys it
// Mapping through vkMapMemory2, which the shim answers itself (quest1_vkshim.c): the BC part reads what the program wrote there.
//! vkMapMemory by `with`, the memory then kept mapped until it is freed.
VkResult q1_bc_map(VkDevice d, VkDeviceMemory m, VkDeviceSize off, VkDeviceSize size, VkMemoryMapFlags fl, PFN_vkMapMemory with, void **out);
bool q1_bc_keeps(VkDeviceMemory m);              //!< kept mapped: not to be unmapped in the driver
void q1_bc_mapped(VkDeviceMemory m, void *start); //!< the memory's offset 0 is at `start`: a placed map
void q1_bc_unmapped(VkDeviceMemory m);            //!< and is there no more
#endif
