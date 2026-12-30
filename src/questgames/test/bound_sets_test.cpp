// Sets that a game never binds (files/src/runtime/hle/vulkan/bound_sets.cpp, #294), on a real Vulkan driver, Mesa's software one: what is
// bound in their place, what the shaders then read, what the log says, and that a game that binds everything gets nothing more.
// With the validation layer beside it (VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation), a word from that fails the test too.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "bound_sets_spv.h"
#include "encore/shader_reads.h"
#include "hle/vulkan/internal.h"

#include <dlfcn.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#define CHECK(x) \
  if (!(x)) { std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); }

PFN_vkGetInstanceProcAddr instance_proc;
PFN_vkGetDeviceProcAddr device_proc;
VkInstance instance;
VkPhysicalDevice physical;
VkDevice device;
VkQueue queue;
VkCommandPool command_pool;
VkCommandBuffer command;
std::vector<void (*)(VkDevice)> release_hooks;
int errors = 0;

// What reaches the driver
struct Bind {
  std::uint32_t first;
  VkDescriptorSet set;
  std::vector<std::uint32_t> offsets;
};
std::vector<Bind> binds;
int pushes = 0, images_made = 0, buffers_made = 0;

template <class F> F raw(const char* name) { return reinterpret_cast<F>(device_proc(device, name)); }
void VKAPI_CALL bind_sets(VkCommandBuffer c, VkPipelineBindPoint p, VkPipelineLayout l, std::uint32_t first, std::uint32_t n,
                          const VkDescriptorSet* sets, std::uint32_t offsets, const std::uint32_t* offset) {
  for (std::uint32_t i = 0; i < n; ++i) binds.push_back({first + i, sets[i], {offset, offset + offsets}});
  raw<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets")(c, p, l, first, n, sets, offsets, offset);
}
void VKAPI_CALL push(VkCommandBuffer c, VkPipelineBindPoint p, VkPipelineLayout l, std::uint32_t set, std::uint32_t n, const VkWriteDescriptorSet* w) {
  ++pushes;
  raw<PFN_vkCmdPushDescriptorSetKHR>("vkCmdPushDescriptorSetKHR")(c, p, l, set, n, w);
}
VkResult VKAPI_CALL create_image(VkDevice d, const VkImageCreateInfo* i, const VkAllocationCallbacks* a, VkImage* o) {
  ++images_made;
  return raw<PFN_vkCreateImage>("vkCreateImage")(d, i, a, o);
}
VkResult VKAPI_CALL create_buffer(VkDevice d, const VkBufferCreateInfo* i, const VkAllocationCallbacks* a, VkBuffer* o) {
  ++buffers_made;
  return raw<PFN_vkCreateBuffer>("vkCreateBuffer")(d, i, a, o);
}

namespace venture::vulkan {
PFN_vkVoidFunction raw_device_proc(VkDevice d, const char* name) {
  const std::string_view n(name);
  if (n == "vkCmdBindDescriptorSets") return reinterpret_cast<PFN_vkVoidFunction>(bind_sets);
  if (n == "vkCmdPushDescriptorSet") return reinterpret_cast<PFN_vkVoidFunction>(push);
  if (n == "vkCreateImage") return reinterpret_cast<PFN_vkVoidFunction>(create_image);
  if (n == "vkCreateBuffer") return reinterpret_cast<PFN_vkVoidFunction>(create_buffer);
  return device_proc(d, name);
}
PFN_vkVoidFunction raw_physical_proc(VkPhysicalDevice, const char* name) { return instance_proc(instance, name); }
VkPhysicalDevice device_physical(VkDevice) { return physical; }
std::vector<std::uint32_t> device_queue_families(VkDevice) { return {0}; }
VkDevice command_device(VkCommandBuffer) { return device; }
void add_device_release_hook(void (*hook)(VkDevice)) { release_hooks.push_back(hook); }
}  // namespace venture::vulkan

// The game's calls: the layer's, else the driver's
template <class F> F vk(const char* name) {
  if (const auto f = venture::vulkan::bound_sets_proc(name)) return reinterpret_cast<F>(f);
  return raw<F>(name);
}
#define VK(name) vk<PFN_##name>(#name)
#define OK(x) CHECK((x) == VK_SUCCESS)

VkBool32 VKAPI_CALL said(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* d, void*) {
  std::printf("VALIDATION %s\n", d->pMessage);
  ++errors;
  return VK_FALSE;
}

struct Memory {
  VkBuffer buffer{};
  std::uint32_t* at = nullptr;
};
Memory buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
  Memory m;
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = usage;
  OK(raw<PFN_vkCreateBuffer>("vkCreateBuffer")(device, &info, nullptr, &m.buffer));
  VkMemoryRequirements needs;
  VK(vkGetBufferMemoryRequirements)(device, m.buffer, &needs);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, needs.size, 0};  // lavapipe has one type, for all
  VkDeviceMemory memory;
  OK(VK(vkAllocateMemory)(device, &ai, nullptr, &memory));
  OK(VK(vkBindBufferMemory)(device, m.buffer, memory, 0));
  OK(VK(vkMapMemory)(device, memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&m.at)));
  return m;
}
using Bindings = std::vector<VkDescriptorSetLayoutBinding>;
VkDescriptorSetLayoutBinding b(std::uint32_t n, VkDescriptorType type, std::uint32_t count = 1) {
  return {n, type, count, VK_SHADER_STAGE_ALL, nullptr};
}
VkDescriptorSetLayout set_layout(const Bindings& bindings, VkDescriptorSetLayoutCreateFlags flags = 0) {
  VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, flags, std::uint32_t(bindings.size()), bindings.data()};
  VkDescriptorSetLayout l;
  OK(VK(vkCreateDescriptorSetLayout)(device, &info, nullptr, &l));
  return l;
}
VkPipelineLayout layout(const std::vector<VkDescriptorSetLayout>& sets, std::uint32_t constants = 0) {
  const VkPushConstantRange range{VK_SHADER_STAGE_ALL, 0, constants};
  VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, std::uint32_t(sets.size()), sets.data(), constants ? 1u : 0u, &range};
  VkPipelineLayout l;
  OK(VK(vkCreatePipelineLayout)(device, &info, nullptr, &l));
  return l;
}
template <std::size_t N> VkShaderModule shader(const std::uint32_t (&code)[N]) {
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, sizeof(code), code};
  VkShaderModule m;
  OK(VK(vkCreateShaderModule)(device, &info, nullptr, &m));
  return m;
}
template <std::size_t N> VkPipeline compute(const std::uint32_t (&code)[N], VkPipelineLayout l) {
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader(code), "main", nullptr};
  info.layout = l;
  VkPipeline p;
  OK(VK(vkCreateComputePipelines)(device, VK_NULL_HANDLE, 1, &info, nullptr, &p));
  VK(vkDestroyShaderModule)(device, info.stage.module, nullptr);  // as engines do: what it read stays known
  return p;
}
VkDescriptorPool pool;
VkDescriptorSet set(VkDescriptorSetLayout l, const std::vector<std::tuple<std::uint32_t, VkDescriptorType, VkDescriptorBufferInfo>>& buffers) {
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 1, &l};
  VkDescriptorSet s;
  OK(VK(vkAllocateDescriptorSets)(device, &info, &s));
  for (const auto& [n, type, what] : buffers) {
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s, n, 0, 1, type, nullptr, &what, nullptr};
    VK(vkUpdateDescriptorSets)(device, 1, &w, 0, nullptr);
  }
  return s;
}
void record(const std::function<void()>& what) {
  binds.clear();
  pushes = images_made = buffers_made = 0;
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  OK(VK(vkBeginCommandBuffer)(command, &begin));
  what();
  OK(VK(vkEndCommandBuffer)(command));
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &command;
  OK(VK(vkQueueSubmit)(queue, 1, &submit, VK_NULL_HANDLE));
  OK(VK(vkQueueWaitIdle)(queue));
}
constexpr auto COMPUTE = VK_PIPELINE_BIND_POINT_COMPUTE;
void use(VkPipeline p) { VK(vkCmdBindPipeline)(command, COMPUTE, p); }
void give(VkPipelineLayout l, std::uint32_t first, const std::vector<VkDescriptorSet>& sets, const std::vector<std::uint32_t>& offsets = {}) {
  VK(vkCmdBindDescriptorSets)(command, COMPUTE, l, first, std::uint32_t(sets.size()), sets.data(), std::uint32_t(offsets.size()), offsets.data());
}
void dispatch() { VK(vkCmdDispatch)(command, 1, 1, 1); }

void open() {
  void* lib = dlopen("libvulkan.so.1", RTLD_NOW);
  CHECK(lib);
  instance_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
  const char* wanted = getenv("VK_INSTANCE_LAYERS");
  const bool validated = wanted && *wanted;
  VkDebugUtilsMessengerCreateInfoEXT listener{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
  listener.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  listener.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
  listener.pfnUserCallback = said;
  const char* debug = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.apiVersion = VK_API_VERSION_1_1;  // as the headset's driver
  VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, validated ? &listener : nullptr, 0, &app, 0, nullptr, validated ? 1u : 0u, &debug};
  OK(reinterpret_cast<PFN_vkCreateInstance>(instance_proc(nullptr, "vkCreateInstance"))(&ii, nullptr, &instance));
  if (validated) {
    VkDebugUtilsMessengerEXT m;
    OK(reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(instance_proc(instance, "vkCreateDebugUtilsMessengerEXT"))(instance, &listener, nullptr, &m));
    std::printf("with the validation layer\n");
  }
  std::uint32_t n = 1;
  reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(instance_proc(instance, "vkEnumeratePhysicalDevices"))(instance, &n, &physical);
  CHECK(n == 1);
  const float priority = 1;
  VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
  VkPhysicalDeviceFeatures features{};
  features.robustBufferAccess = features.shaderSampledImageArrayDynamicIndexing = features.fragmentStoresAndAtomics = VK_TRUE;
  const char* extension = VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME;
  VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &qi, 0, nullptr, 1, &extension, &features};
  OK(reinterpret_cast<PFN_vkCreateDevice>(instance_proc(instance, "vkCreateDevice"))(physical, &di, nullptr, &device));
  device_proc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(instance_proc(instance, "vkGetDeviceProcAddr"));
  VK(vkGetDeviceQueue)(device, 0, 0, &queue);
  VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
  OK(VK(vkCreateCommandPool)(device, &ci, nullptr, &command_pool));
  VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
  OK(VK(vkAllocateCommandBuffers)(device, &ai, &command));
  const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 32}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 32}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 32}};
  VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 32, 3, sizes};
  OK(VK(vkCreateDescriptorPool)(device, &pi, nullptr, &pool));
}

constexpr auto UNIFORM = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, UNIFORM_AT = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
               STORED = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, PICTURE = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;

void an_input_attachment();

int main() {
  // what the shaders read
  {
    const auto r = encore::shader_reads(spv_game);
    CHECK(r && r->size() == 3 && (*r)[0].set == 0 && (*r)[1].set == 1 && (*r)[2].binding == 1);  // not set 2
    const auto all = encore::shader_reads(spv_every_kind);
    CHECK(all && all->size() == 21);
    const auto at = [&](std::uint32_t n) { return (*all)[n + 1]; };
    using Dim = encore::Read::Dim;
    using Number = encore::Read::Number;
    CHECK(at(0).dim == Dim::none && at(4).dim == Dim::d2 && !at(4).layered && at(5).layered && at(6).dim == Dim::cube && at(7).dim == Dim::d3);
    CHECK(at(9).number == Number::sint && at(10).number == Number::uint && at(10).layered && at(11).depth && !at(4).depth);
    CHECK(at(13).dim == Dim::none && at(14).dim == Dim::buffer && at(16).format == 33 && at(17).format == 2 && at(19).multisampled);
    const std::uint32_t nothing[] = {1, 2, 3, 4, 5, 6};
    CHECK(!encore::shader_reads(nothing));
    for (std::size_t n = 0; n < std::size(spv_game); ++n) (void)encore::shader_reads(std::vector(spv_game, spv_game + n));  // cut short
  }
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  open();
  const auto out = buffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), numbers = buffer(1024, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
  const auto l_out = set_layout({b(0, STORED)});
  const auto s_out = set(l_out, {{0, STORED, {out.buffer, 0, VK_WHOLE_SIZE}}});

  // one of everything, bound by nobody
  const auto l_every = set_layout({b(0, UNIFORM), b(1, UNIFORM_AT), b(2, STORED), b(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC), b(4, PICTURE, 3),
                                   b(5, PICTURE), b(6, PICTURE), b(7, PICTURE), b(8, PICTURE), b(9, PICTURE), b(10, PICTURE), b(11, PICTURE),
                                   b(12, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE), b(13, VK_DESCRIPTOR_TYPE_SAMPLER), b(14, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER),
                                   b(15, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER), b(16, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
                                   b(17, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE), b(18, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER), b(19, PICTURE)});
  const auto p_every = layout({l_out, l_every});
  const auto every = compute(spv_every_kind, p_every);
  for (int time = 0; time < 2; ++time) {
    out.at[0] = out.at[1] = out.at[2] = 99;
    std::printf("-- one of everything\n");
    record([&] { use(every), give(p_every, 0, {s_out}), dispatch(); });
    std::printf("read %u, done %u, shadow %u\n", out.at[0], out.at[1], out.at[2]);
    CHECK(out.at[0] == 0 && out.at[1] == 42 && out.at[2] == 0);  // zeros, the second time too, though the shader wrote where it may
    CHECK(binds.size() == 3 && binds[0].first == 0 && binds[1].first == 1 && binds[1].offsets.size() == 2 && binds[2].set == s_out);
    CHECK((images_made > 0) == (time == 0) && (buffers_made > 0) == (time == 0));  // made once
  }

  // a game's: everything is bound before the pipeline, or after it
  const auto l_a = set_layout({b(0, UNIFORM_AT)}), l_b = set_layout({b(0, UNIFORM), b(1, STORED)}), l_c = set_layout({b(0, UNIFORM)});
  const auto p_game = layout({l_a, l_b, l_c});
  const auto game = compute(spv_game, p_game);
  for (std::uint32_t i = 0; i < 4; ++i) numbers.at[i * 64] = 100 + i;
  const auto s_a = set(l_a, {{0, UNIFORM_AT, {numbers.buffer, 0, 256}}});
  const auto s_b = set(l_b, {{0, UNIFORM, {numbers.buffer, 256, 256}}, {1, STORED, {out.buffer, 0, VK_WHOLE_SIZE}}});
  std::printf("-- sets, then the pipeline\n");
  record([&] { give(p_game, 0, {s_a, s_b}, {512}), use(game), dispatch(), use(game), dispatch(); });
  CHECK(out.at[0] == 203 && binds.size() == 2 && !images_made && !buffers_made);  // nothing more; and no word of set 2, which is not read
  std::printf("-- the pipeline, then sets\n");
  record([&] {
    use(game);
    for (int i = 0; i < 5; ++i) give(p_game, 0, {s_a, s_b}, {512}), dispatch();
    use(every);  // another pipeline between, not used: the game's sets stay where they are
    use(game), give(p_game, 0, {s_a, s_b}, {512}), dispatch();
  });
  CHECK(out.at[0] == 203 && binds.size() == 2 + 12);  // one more for each of its two sets, once
  std::printf("-- the lower set is missing\n");
  record([&] { give(p_game, 1, {s_b}), use(game), dispatch(); });
  CHECK(out.at[0] == 101 && binds.size() == 3 && binds[1].first == 0 && binds[1].offsets.size() == 1 && binds[2].first == 1 && binds[2].set == s_b);

  std::printf("-- the same set, taken for two kinds of picture\n");
  const auto l_picture = set_layout({b(0, PICTURE)});
  const auto p_picture = layout({l_out, l_picture});
  const auto flat = compute(spv_flat_picture, p_picture), layered = compute(spv_layered_picture, p_picture);
  record([&] { give(p_picture, 0, {s_out}), use(flat), dispatch(), use(layered), dispatch(), use(flat), dispatch(); });
  CHECK(out.at[0] == 0 && out.at[1] == 42 && binds.size() == 4 && binds[1].set != binds[2].set && binds[1].set == binds[3].set);

  std::printf("-- sets for the next pipeline, whose layout is another\n");
  const auto p_other = layout({l_out, l_picture}, 16);
  const auto other = compute(spv_flat_picture, p_other);
  record([&] { give(p_picture, 0, {s_out}), use(flat), dispatch(), give(p_other, 0, {s_out}), use(other), dispatch(); });
  CHECK(binds.size() == 4 && binds[2].set == s_out && binds[3].first == 1);  // the stand-in again, after the game's and for the pipeline that comes
  std::printf("-- a set of a layout that is not compatible\n");
  const int before = errors;
  record([&] { give(p_picture, 0, {s_out}), use(other); });
  CHECK(binds.size() == 2 && binds[1].first == 1);  // the game's stays
  CHECK(errors == before);

  std::printf("-- pushed\n");
  const auto l_pushed = set_layout({b(0, PICTURE)}, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);
  const auto p_pushed = layout({l_out, l_pushed});
  const auto pushed = compute(spv_flat_picture, p_pushed);
  out.at[1] = 0;
  record([&] { give(p_pushed, 0, {s_out}), use(pushed), dispatch(); });
  CHECK(pushes == 1 && binds.size() == 1 && out.at[0] == 0 && out.at[1] == 42);

  an_input_attachment();

  std::printf("-- what cannot be had\n");
  const auto p_gone = layout({l_out, l_picture, l_c});
  const auto gone = compute(spv_flat_picture, p_gone);
  VK(vkDestroyPipelineLayout)(device, p_gone, nullptr);
  record([&] { use(gone); });
  CHECK(binds.empty());

  for (const auto& note : venture::vulkan::bound_sets_fault_notes()) std::printf("note: %s\n", note.c_str());
  OK(VK(vkDeviceWaitIdle)(device));
  for (auto hook : release_hooks) hook(device);
  CHECK(!errors);
  std::printf("OK\n");
  std::fflush(stdout);
  _exit(0);
}

// Graphics: a pass that reads a picture as an input attachment, with neither of its sets bound
void an_input_attachment() {
  std::printf("-- an input attachment, in a pass\n");
  const auto l_u = set_layout({b(0, UNIFORM)});
  const VkDescriptorSetLayoutBinding input{0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  const auto l_input = set_layout({input});
  const auto l = layout({l_u, l_input});
  VkAttachmentDescription attachments[2]{};
  for (auto& a : attachments) {
    a.format = VK_FORMAT_R8G8B8A8_UNORM;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  }
  const VkAttachmentReference read{0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, drawn{1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sub{};
  sub.inputAttachmentCount = sub.colorAttachmentCount = 1;
  sub.pInputAttachments = &read;
  sub.pColorAttachments = &drawn;
  VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 2, attachments, 1, &sub, 0, nullptr};
  VkRenderPass pass;
  OK(VK(vkCreateRenderPass)(device, &ri, nullptr, &pass));
  VkImage images[2];
  VkImageView views[2];
  for (int i = 0; i < 2; ++i) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, nullptr, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {8, 8, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT};
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    OK(raw<PFN_vkCreateImage>("vkCreateImage")(device, &info, nullptr, &images[i]));
    VkMemoryRequirements needs;
    VK(vkGetImageMemoryRequirements)(device, images[i], &needs);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, needs.size, 0};
    VkDeviceMemory memory;
    OK(VK(vkAllocateMemory)(device, &ai, nullptr, &memory));
    OK(VK(vkBindImageMemory)(device, images[i], memory, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, images[i], VK_IMAGE_VIEW_TYPE_2D, info.format, {}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    OK(VK(vkCreateImageView)(device, &vi, nullptr, &views[i]));
  }
  VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, pass, 2, views, 8, 8, 1};
  VkFramebuffer framebuffer;
  OK(VK(vkCreateFramebuffer)(device, &fi, nullptr, &framebuffer));
  const VkPipelineShaderStageCreateInfo stages[] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, shader(spv_whole), "main", nullptr},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, shader(spv_input), "main", nullptr}};
  const VkPipelineVertexInputStateCreateInfo vertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  const VkViewport viewport{0, 0, 8, 8, 0, 1};
  const VkRect2D area{{0, 0}, {8, 8}};
  const VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, &viewport, 1, &area};
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.lineWidth = 1;
  VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blend{};
  blend.colorWriteMask = 15;
  VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blending.attachmentCount = 1;
  blending.pAttachments = &blend;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &vertices;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &view;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &samples;
  info.pColorBlendState = &blending;
  info.layout = l;
  info.renderPass = pass;
  VkPipeline pipeline;
  OK(VK(vkCreateGraphicsPipelines)(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
  const auto seen = buffer(8 * 8 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  record([&] {
    const VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, pass, framebuffer, area, 0, nullptr};
    VK(vkCmdBeginRenderPass)(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
    VK(vkCmdBindPipeline)(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    VK(vkCmdDraw)(command, 3, 1, 0, 0);
    VK(vkCmdEndRenderPass)(command);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {8, 8, 1};
    VK(vkCmdCopyImageToBuffer)(command, images[1], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, seen.buffer, 1, &copy);
  });
  CHECK(binds.size() == 2);
  for (int i = 0; i < 64; ++i) CHECK((seen.at[i] | 0x100) >> 8 == 0xff0081 || (seen.at[i] | 0x100) >> 8 == 0xff007f);
}
