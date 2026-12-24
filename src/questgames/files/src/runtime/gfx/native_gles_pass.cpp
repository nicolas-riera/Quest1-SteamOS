// A game's pictures into SteamVR's images by one Vulkan pass (native_gles_internal.h, CopyWay).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// It turns, scales and converts, and is right on the headset's driver, whose vkCmdBlitImage is not: that one draws nothing with its offsets
// turned round, and reads an sRGB8 gralloc image without decoding it (headset, 2026-12-24). src/vklayer-steamvr copies pictures the
// same way (quest1_modifier_copy.c). It runs in every frame, so: two layers in one pass, the images that SteamVR gives are
// taken as they come (undefined) and left as OpenXR wants them by the pass itself, and the game's need one barrier in all.
#include <algorithm>
#include <mutex>
#include <vector>

#include "gfx/native_copy_spv.h"
#include "gfx/native_gles_internal.h"
#include "gfx/native_gles_rules.h"

namespace venture::gfx::native_gles {
namespace {
#define ENCORE_PASS_CALLS(X)                                                                                                  \
  X(CreateImageView) X(DestroyImageView) X(CreateRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateShaderModule) \
  X(DestroyShaderModule) X(CreatePipelineLayout) X(CreateGraphicsPipelines) X(CreateDescriptorSetLayout) X(CreateDescriptorPool) \
  X(AllocateDescriptorSets) X(FreeDescriptorSets) X(UpdateDescriptorSets) X(CreateSampler) X(CmdBeginRenderPass) X(CmdEndRenderPass) \
  X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdSetViewport) X(CmdSetScissor) X(CmdDraw)
struct Commands {
#define X(name) PFN_vk##name name = nullptr;
  ENCORE_PASS_CALLS(X)
#undef X
};
struct Pass {
  VkFormat format;
  std::uint32_t layers;
  VkRenderPass pass;
};
struct Pipeline {
  VkFormat format;
  std::uint32_t layers;
  bool encoded;
  VkPipeline pipeline;
};
struct Framebuffer {  // SteamVR's images, kept until it takes them away (forget_images)
  VkImage image;
  std::uint32_t layer, layers;
  VkImageView view;
  VkFramebuffer framebuffer;
};
struct Where {
  float rows[2], layer;
};
constexpr std::uint32_t kPictures = 256;  // a pool's descriptor sets
struct Kit {
  VkDevice device{};
  Commands call;
  VkDescriptorSetLayout set_layout{};
  VkPipelineLayout layout{};
  VkSampler sampler{};
  VkDescriptorPool pool{};
  std::vector<Pass> passes;
  std::vector<Pipeline> pipelines;
  std::vector<Framebuffer> framebuffers;
  std::vector<const Storage*> known;  // every picture that can be a source
};
std::recursive_mutex lock;
Kit& kit() {
  static auto* k = new Kit;
  return *k;
}
Kit& ready() {
  auto& k = kit();
  const auto device = gpu_device_state().device;
  if (k.device == device) return k;
  auto known = std::move(k.known);
  k = {};  // (another device: what was made in the first went with it)
  k.known = std::move(known);
#define X(name) \
  if (!(k.call.name = reinterpret_cast<PFN_vk##name>(device_call("vk" #name)))) stop("vk" #name " is missing");
  ENCORE_PASS_CALLS(X)
#undef X
  VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
  sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  check(k.call.CreateSampler(device, &sampler, nullptr, &k.sampler), "vkCreateSampler");
  const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &k.sampler};
  const VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &binding};
  check(k.call.CreateDescriptorSetLayout(device, &set, nullptr, &k.set_layout), "vkCreateDescriptorSetLayout");
  const VkPushConstantRange constants{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Where)};
  const VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &k.set_layout, 1, &constants};
  check(k.call.CreatePipelineLayout(device, &layout, nullptr, &k.layout), "vkCreatePipelineLayout");
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kPictures};
  const VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
                                        kPictures, 1, &size};
  check(k.call.CreateDescriptorPool(device, &pool, nullptr, &k.pool), "vkCreateDescriptorPool");
  k.device = device;
  return k;
}
VkRenderPass pass_for(Kit& k, VkFormat format, std::uint32_t layers) {
  for (const auto& p : k.passes)
    if (p.format == format && p.layers == layers) return p.pass;
  VkAttachmentDescription a{};
  a.format = format;
  a.samples = VK_SAMPLE_COUNT_1_BIT;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;  // every texel is drawn
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  const VkAttachmentReference colour{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &colour;
  const std::uint32_t mask = (1u << layers) - 1;
  const VkRenderPassMultiviewCreateInfo views{VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO, nullptr, 1, &mask};
  const VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, layers > 1 ? &views : nullptr, 0, 1, &a, 1, &subpass};
  VkRenderPass pass{};
  check(k.call.CreateRenderPass(k.device, &info, nullptr, &pass), "vkCreateRenderPass");
  k.passes.push_back({format, layers, pass});
  return pass;
}
VkPipeline pipeline_for(Kit& k, VkFormat format, std::uint32_t layers, bool encoded) {
  for (const auto& p : k.pipelines)
    if (p.format == format && p.layers == layers && p.encoded == encoded) return p.pipeline;
  struct Modules {
    Kit& k;
    VkShaderModule of[2]{};
    ~Modules() {
      for (auto m : of)
        if (m) k.call.DestroyShaderModule(k.device, m, nullptr);
    }
  } modules{k};
  VkPipelineShaderStageCreateInfo stages[2]{};
  const VkBool32 value = encoded;
  const VkSpecializationMapEntry entry{0, 0, sizeof(value)};
  const VkSpecializationInfo special{1, &entry, sizeof(value), &value};
  for (int i = 0; i < 2; ++i) {
    VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    code.codeSize = i ? sizeof(native_copy_frag) : sizeof(native_copy_vert);
    code.pCode = i ? native_copy_frag : native_copy_vert;
    check(k.call.CreateShaderModule(k.device, &code, nullptr, &modules.of[i]), "vkCreateShaderModule");
    stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
    stages[i].module = modules.of[i];
    stages[i].pName = "main";
    if (i) stages[i].pSpecializationInfo = &special;
  }
  const VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.lineWidth = 1;
  VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState all{};
  all.colorWriteMask = 15;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &all;
  const VkDynamicState changing[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  const VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, changing};
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &input;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &samples;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic;
  info.layout = k.layout;
  info.renderPass = pass_for(k, format, layers);
  VkPipeline pipeline{};
  check(k.call.CreateGraphicsPipelines(k.device, {}, 1, &info, nullptr, &pipeline), "vkCreateGraphicsPipelines");
  k.pipelines.push_back({format, layers, encoded, pipeline});
  return pipeline;
}
VkImageView view_of(Kit& k, VkImage image, VkFormat format, VkImageViewType type, std::uint32_t layer, std::uint32_t layers) {
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = image;
  info.viewType = type;
  info.format = format;
  info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, layers};
  VkImageView view{};
  check(k.call.CreateImageView(k.device, &info, nullptr, &view), "vkCreateImageView");
  return view;
}
VkFramebuffer framebuffer_for(Kit& k, const Target& to, std::uint32_t layers) {
  for (const auto& f : k.framebuffers)
    if (f.image == to.image && f.layer == to.layer && f.layers == layers) return f.framebuffer;
  Framebuffer f{to.image, to.layer, layers};
  f.view = view_of(k, to.image, to.format, layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, to.layer, layers);
  const VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, pass_for(k, to.format, layers), 1, &f.view,
                                     to.size.width, to.size.height, 1};
  if (const auto r = k.call.CreateFramebuffer(k.device, &info, nullptr, &f.framebuffer); r != VK_SUCCESS) {
    k.call.DestroyImageView(k.device, f.view, nullptr);
    check(r, "vkCreateFramebuffer");
  }
  k.framebuffers.push_back(f);
  return f.framebuffer;
}
// The bytes as they are: this driver reads an sRGB8 image of a gralloc buffer without decoding it in one place and not in another.
VkImage bytes_of(const Storage& s) { return s.bytes ? s.bytes : s.image; }
VkDescriptorSet picture_for(Kit& k, const Storage& s) {
  if (s.picture) return s.picture;
  const auto format = s.bytes ? VK_FORMAT_R8G8B8A8_UNORM : s.shape.format;
  if (!s.view) s.view = view_of(k, bytes_of(s), format, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, s.shape.layers);
  const VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, k.pool, 1, &k.set_layout};
  check(k.call.AllocateDescriptorSets(k.device, &info, &s.picture), "vkAllocateDescriptorSets");
  const VkDescriptorImageInfo image{{}, s.view, VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = s.picture;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &image;
  k.call.UpdateDescriptorSets(k.device, 1, &write, 0, nullptr);
  return s.picture;
}
}  // namespace

void record_pass(VkCommandBuffer c, const Job* jobs, std::size_t count) {
  std::lock_guard one(lock);
  auto& k = ready();
  std::vector<VkImageMemoryBarrier> drawn;
  for (std::size_t i = 0; i < count; ++i) {
    const auto& from = *jobs[i].from;
    const auto image = bytes_of(from);
    if (std::ranges::any_of(drawn, [&](const auto& b) { return b.image == image; })) continue;
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = from.buffer ? VK_QUEUE_FAMILY_IGNORED : VK_QUEUE_FAMILY_EXTERNAL;
    b.dstQueueFamilyIndex = from.buffer ? VK_QUEUE_FAMILY_IGNORED : gpu_device_state().queue_family;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, from.shape.layers};
    drawn.push_back(b);
  }
  vk.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                        std::uint32_t(drawn.size()), drawn.data());
  for (std::size_t i = 0; i < count; ++i) {
    const auto& job = jobs[i];
    const auto& to = job.to;
    const VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, pass_for(k, to.format, job.layers),
                                      framebuffer_for(k, to, job.layers), {{0, 0}, to.size}};
    const auto pipeline = pipeline_for(k, to.format, job.layers, job.encoded);
    const auto picture = picture_for(k, *job.from);
    k.call.CmdBeginRenderPass(c, &begin, VK_SUBPASS_CONTENTS_INLINE);
    k.call.CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    k.call.CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, k.layout, 0, 1, &picture, 0, nullptr);
    const VkViewport port{0, 0, float(to.size.width), float(to.size.height), 0, 1};
    const VkRect2D whole{{0, 0}, to.size};
    k.call.CmdSetViewport(c, 0, 1, &port);
    k.call.CmdSetScissor(c, 0, 1, &whole);
    const Where where{{job.turned ? 1.f : 0.f, job.turned ? 0.f : 1.f}, float(job.layer)};
    k.call.CmdPushConstants(c, k.layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(where), &where);
    k.call.CmdDraw(c, 3, 1, 0, 0);
    k.call.CmdEndRenderPass(c);
  }
  for (auto& b : drawn) {  // only the memory that is not a gralloc buffer changes hands
    std::swap(b.srcQueueFamilyIndex, b.dstQueueFamilyIndex);
    b.srcAccessMask = 0;
    b.dstAccessMask = 0;
  }
  std::erase_if(drawn, [](const auto& b) { return b.dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED; });
  if (!drawn.empty())
    vk.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                          std::uint32_t(drawn.size()), drawn.data());
}

void know(const Storage& s) {
  std::lock_guard one(lock);
  kit().known.push_back(&s);
}
void forget(const Storage& s) {
  std::lock_guard one(lock);
  auto& k = kit();
  std::erase(k.known, &s);
  if (s.picture) k.call.FreeDescriptorSets(k.device, k.pool, 1, &s.picture);
  if (s.view) k.call.DestroyImageView(k.device, s.view, nullptr);
  s.picture = {};
  s.view = {};
}
void forget_images(const VkImage* images, std::size_t count) {
  try {
    finish();
  } catch (...) {
  }
  std::lock_guard one(lock);
  auto& k = kit();
  std::erase_if(k.framebuffers, [&](const Framebuffer& f) {
    if (std::find(images, images + count, f.image) == images + count) return false;
    k.call.DestroyFramebuffer(k.device, f.framebuffer, nullptr);
    k.call.DestroyImageView(k.device, f.view, nullptr);
    return true;
  });
}
bool record_copy(VkCommandBuffer c, const VkImage* layers, std::uint32_t first, std::uint32_t count, VkImage to, VkFormat format, VkExtent2D size,
                 bool turned, std::string* error) {
  try {
    std::lock_guard one(lock);
    std::vector<Job> jobs;
    for (std::uint32_t i = 0; i < count;) {
      const auto image = layers[first + i];
      const auto it = std::ranges::find_if(kit().known, [&](const Storage* s) { return s->image == image; });
      if (it == kit().known.end()) stop("a picture that is not one of the game's");
      const auto& from = **it;
      // a texture of the game's stands for all its layers, a copy for its one
      const std::uint32_t together = from.shape.layers > 1 ? count - i : 1;
      jobs.push_back({&from, from.shape.layers > 1 ? first + i : 0, together, from.shape.format == VK_FORMAT_R8G8B8A8_SRGB, turned,
                      {to, format, size, 1, i}});
      i += together;
    }
    record_pass(c, jobs.data(), jobs.size());
    return true;
  } catch (const std::exception& e) {
    if (error) *error = e.what();
    return false;
  }
}
}  // namespace venture::gfx::native_gles
