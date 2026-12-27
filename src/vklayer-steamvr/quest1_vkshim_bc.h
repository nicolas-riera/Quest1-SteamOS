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
#endif
