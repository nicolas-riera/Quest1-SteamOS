// Descriptor sets that a pipeline's shaders read and the game never bound: something harmless is bound there, and the log says so.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Venture's file of this name (0.3.3), with another remedy, since 2026-12-30 (#294, docs/quest-games.md "A set that nobody bound"). Its own
// binds null descriptors, which the Quest 1's driver does not have, so that nothing was done there but a line in the log. Here:
//
// - What is bound are sets of real things, one texel or a few zeros each (encore/stand_ins.h), of the kinds that the shaders take them for.
// - Which sets a pipeline needs is read in its shaders (encore/shader_reads.h). Vulkan wants those bound that they read ("statically
//   used"), not all those in the pipeline layout; Venture counted the latter. Pipelines of one layout whose shaders read alike share a record.
// - The log speaks of a set when a pipeline was used up to the next one, or to the end of the recording, without it. Venture's line came as
//   the pipeline was bound, and a game may well bind its sets after that: it says nothing about what the game drew with.
//
// As before: it sits above the texture layer, so it sees the game's commands with the game's handles, and hooks no draw. Per command buffer
// and bind point it keeps which set indices were bound or pushed since vkBeginCommandBuffer, and with which layout (a hash of what
// makes two layouts compatible). As a pipeline is bound, each index that its shaders read and that holds nothing gets a stand-in; the
// game's own set, bound later, takes its place. So a game that binds its sets first costs a few comparisons more, one that binds the pipeline first
// at most one bind more for each set index of a command buffer.
//
// What the game bound is never replaced, not even by a pipeline whose layout is not compatible with it: a game may bind a pipeline, use nothing
// of it and go back to the one before, whose sets are still valid then; and the driver takes many a set that the letter of Vulkan does not. The log names
// those too.
//
// Pipelines and pipeline layouts are found in read-mostly tables without locks, and command buffer records through a per-thread cache (a
// command buffer is recorded by one thread at a time), so a bind takes no lock. VENTURE_VULKAN_UNBOUND_SETS=log only counts and logs, =0
// turns the layer off.
#include "hle/vulkan/internal.h"
#include "common/environment.h"
#include "common/log.h"
#include "encore/shader_reads.h"
#include "encore/stand_ins.h"
#include "gfx/queue_sync.h"
#include "hle/vulkan/vulkan.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace venture::vulkan {
namespace {
std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
  h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
  h *= 0xff51afd7ed558ccdull;
  return h ^ (h >> 33);
}
}  // namespace

std::uint64_t set_layout_hash(const VkDescriptorSetLayoutCreateInfo& info) {
  std::uint64_t h = mix(0x5e7c0de5ull, info.flags);
  const VkDescriptorBindingFlags* flags = nullptr;
  for (auto* next = static_cast<const VkBaseInStructure*>(info.pNext); next; next = next->pNext)
    if (next->sType == VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO) {
      const auto& f = *reinterpret_cast<const VkDescriptorSetLayoutBindingFlagsCreateInfo*>(next);
      if (f.bindingCount == info.bindingCount) flags = f.pBindingFlags;
    }
  std::vector<std::uint32_t> order;
  for (std::uint32_t i = 0; info.pBindings && i < info.bindingCount; ++i) order.push_back(i);
  std::ranges::sort(order, {}, [&](std::uint32_t i) { return info.pBindings[i].binding; });
  for (const auto i : order) {
    const auto& b = info.pBindings[i];
    h = mix(h, b.binding);
    h = mix(h, std::uint64_t(b.descriptorType));
    h = mix(h, b.descriptorCount);
    h = mix(h, b.stageFlags);
    h = mix(h, flags ? flags[i] : 0);
    if (b.pImmutableSamplers && (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER ||
                                 b.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER))
      for (std::uint32_t j = 0; j < b.descriptorCount; ++j)
        h = mix(h, reinterpret_cast<std::uint64_t>(b.pImmutableSamplers[j]));
  }
  return h;
}
PipelineLayoutShape pipeline_layout_shape(std::span<const SetLayoutShape> sets,
                                          std::span<const VkPushConstantRange> ranges) {
  PipelineLayoutShape shape;
  std::uint64_t h = mix(0x9u, ranges.size());
  for (const auto& r : ranges) h = mix(mix(mix(h, r.stageFlags), r.offset), r.size);
  shape.count = std::uint32_t(std::min<std::size_t>(sets.size(), max_tracked_sets));
  for (std::uint32_t i = 0; i < shape.count; ++i) {
    h = mix(h, sets[i].hash);
    shape.prefix[i] = h;
    if (sets[i].used) shape.required |= 1u << i;
    if (sets[i].push) shape.push |= 1u << i;
  }
  return shape;
}
void BindPointSets::bind(const PipelineLayoutShape* layout, std::uint32_t first, std::uint32_t count) {
  const auto end = std::min<std::uint64_t>(std::uint64_t(first) + count, max_tracked_sets);
  for (std::uint64_t i = first; i < end; ++i) {
    bound |= 1u << i;
    compat[i] = layout && i < layout->count ? layout->prefix[i] : unknown;
  }
}
BindPointSets::Unmet BindPointSets::unmet(const PipelineLayoutShape& pipeline) const {
  Unmet u;
  for (auto m = pipeline.required; m; m &= m - 1) {
    const auto i = std::countr_zero(m);
    const auto bit = 1u << i;
    if (!(bound & bit)) u.missing |= bit;
    else if (compat[i] != unknown && compat[i] != pipeline.prefix[i]) u.incompatible |= bit;
  }
  return u;
}

namespace {
enum class Mode { off, log, guard };
Mode mode() {
  static const Mode value = [] {
    const auto* v = venture::environment::getenv("VENTURE_VULKAN_UNBOUND_SETS");
    if (v && std::string_view(v) == "0") return Mode::off;
    if (v && std::string_view(v) == "log") return Mode::log;
    return Mode::guard;
  }();
  return value;
}

struct SetRecord {
  VkDevice device{};
  std::uint64_t hash = 0;
  bool used = false, push = false;
  bool poolable = true;  // a set can be allocated from a pool of ours
  std::uint32_t dynamic = 0;  // dynamic buffer descriptors: offsets a bind supplies
  VkDescriptorPoolCreateFlags pool_flags = 0;
  std::vector<encore::SetBinding> bindings;
};
using Reads = std::vector<encore::Read>;
// A pipeline layout; or, with `reads`, the same one as the shaders of some pipelines read it: `shape.required` has their sets alone.
struct LayoutRecord {
  VkDevice device{};
  VkPipelineLayout handle{};
  const LayoutRecord* base = nullptr;  // of one with `reads`: the layout itself, which knows whether it lives
  std::shared_ptr<const Reads> reads;  // nullptr: not known
  mutable std::atomic<bool> alive{true};
  mutable std::atomic<bool> logged{false}, logged_incompatible{false};
  mutable std::atomic<std::uint32_t> unguardable{0};  // set indices without a stand-in
  PipelineLayoutShape shape;
  std::array<std::uint64_t, max_tracked_sets> kinds{};  // equal: a stand-in made for one does for the other
  std::array<std::shared_ptr<const SetRecord>, max_tracked_sets> sets;
  mutable std::array<std::atomic<VkDescriptorSet>, max_tracked_sets> stand_ins{};
  bool lives() const { return (base ? base : this)->alive.load(std::memory_order_relaxed); }
};
struct DeviceRecord {
  // Pipeline layout records live as long as the device: command buffer state
  // points at them, and a game may destroy a layout after creating pipelines.
  std::deque<std::unique_ptr<LayoutRecord>> layouts;
  std::map<std::pair<const LayoutRecord*, std::uint64_t>, std::vector<const LayoutRecord*>> by_reads;
  std::unique_ptr<encore::StandIns> things;
  std::map<std::uint64_t, VkDescriptorSet> sets;  // stand-ins, by LayoutRecord::kinds
};

template <class Handle> std::uint64_t key_of(Handle handle) {
  return reinterpret_cast<std::uint64_t>(handle);
}

// Handle to layout record, read without a lock. Writers (object creation and
// destruction) serialize on the table's mutex and publish a slot's value before
// its key. A full table is replaced by a larger one; the old one is kept, since
// a reader may still be probing it.
class HandleTable {
 public:
  const LayoutRecord* find(std::uint64_t key) const {
    const auto* t = current_.load(std::memory_order_acquire);
    if (!t || key == empty || key == tomb) return nullptr;
    for (auto i = slot_of(key, t->mask);; i = (i + 1) & t->mask) {
      const auto k = t->slots[i].key.load(std::memory_order_acquire);
      if (k == key) return t->slots[i].value.load(std::memory_order_relaxed);
      if (k == empty) return nullptr;
    }
  }
  void insert(std::uint64_t key, const LayoutRecord* value) {
    if (key == empty || key == tomb) return;
    std::lock_guard lock(mutex_);
    auto* t = current_.load(std::memory_order_relaxed);
    if (auto* slot = locate(t, key)) {
      slot->value.store(value, std::memory_order_release);
      return;
    }
    if (!t || (t->used + 1) * 2 > t->mask + 1) t = grow(t);
    place(*t, key, value);
  }
  void erase(std::uint64_t key) {
    std::lock_guard lock(mutex_);
    auto* t = current_.load(std::memory_order_relaxed);
    if (auto* slot = locate(t, key)) {
      slot->key.store(tomb, std::memory_order_release);
      --t->live;
    }
  }
  template <class F> void erase_if(F&& f) {
    std::lock_guard lock(mutex_);
    auto* t = current_.load(std::memory_order_relaxed);
    for (std::size_t i = 0; t && i <= t->mask; ++i) {
      auto& s = t->slots[i];
      const auto k = s.key.load(std::memory_order_relaxed);
      if (k != empty && k != tomb && f(s.value.load(std::memory_order_relaxed))) {
        s.key.store(tomb, std::memory_order_release);
        --t->live;
      }
    }
  }

 private:
  static constexpr std::uint64_t empty = 0, tomb = ~std::uint64_t(0);
  struct Slot {
    std::atomic<std::uint64_t> key{empty};
    std::atomic<const LayoutRecord*> value{nullptr};
  };
  struct Table {
    explicit Table(std::size_t n) : mask(n - 1), slots(std::make_unique<Slot[]>(n)) {}
    std::size_t mask, used = 0, live = 0;
    std::unique_ptr<Slot[]> slots;
  };
  static std::size_t slot_of(std::uint64_t key, std::size_t mask) {
    return std::size_t((key * 0x9e3779b97f4a7c15ull) >> 29) & mask;
  }
  static Slot* locate(Table* t, std::uint64_t key) {
    if (!t) return nullptr;
    for (auto i = slot_of(key, t->mask);; i = (i + 1) & t->mask) {
      const auto k = t->slots[i].key.load(std::memory_order_relaxed);
      if (k == key) return &t->slots[i];
      if (k == empty) return nullptr;
    }
  }
  static void place(Table& t, std::uint64_t key, const LayoutRecord* value) {
    for (auto i = slot_of(key, t.mask);; i = (i + 1) & t.mask) {
      auto& s = t.slots[i];
      const auto k = s.key.load(std::memory_order_relaxed);
      if (k != empty && k != tomb) continue;
      if (k == empty) ++t.used;
      ++t.live;
      s.value.store(value, std::memory_order_relaxed);
      s.key.store(key, std::memory_order_release);
      return;
    }
  }
  Table* grow(Table* old) {
    std::size_t n = 1024;
    while (old && n < old->live * 4) n *= 2;
    auto table = std::make_unique<Table>(n);
    for (std::size_t i = 0; old && i <= old->mask; ++i) {
      const auto k = old->slots[i].key.load(std::memory_order_relaxed);
      if (k != empty && k != tomb) place(*table, k, old->slots[i].value.load(std::memory_order_relaxed));
    }
    auto* t = table.get();
    tables_.push_back(std::move(table));
    current_.store(t, std::memory_order_release);
    return t;
  }
  std::mutex mutex_;
  std::atomic<Table*> current_{nullptr};
  std::vector<std::unique_ptr<Table>> tables_;
};

std::shared_mutex objects_mutex;  // object creation and destruction, null set creation
std::unordered_map<VkDescriptorSetLayout, std::shared_ptr<const SetRecord>> set_layouts;
std::map<std::pair<VkDevice, std::uint64_t>, std::vector<VkDescriptorSetLayout>> alive_by_hash;
std::unordered_map<VkDescriptorUpdateTemplate, VkPipelineBindPoint> push_templates;
std::map<std::pair<VkDevice, VkShaderModule>, std::shared_ptr<const Reads>> shaders;  // one that could not be read is not here
std::set<std::pair<VkDevice, VkSampler>> converting_samplers;
std::map<VkDevice, DeviceRecord> devices;
HandleTable pipeline_layouts, pipelines;

// What a bind gave, to give it again: a set bound at a lower index makes Vulkan forget those above it if that index held nothing before.
struct Held {
  static constexpr std::uint32_t most_offsets = 6;
  VkDescriptorSet set{};
  std::uint32_t offsets = 0;  // above most_offsets: not kept, and the set is not bound again
  std::array<std::uint32_t, most_offsets> offset{};
};
constexpr std::uint32_t held_sets = 8;  // this driver takes 4
struct Point {
  const LayoutRecord* pipeline = nullptr;
  VkPipeline handle{};
  BindPointSets sets;
  std::uint32_t watch = 0;     // set indices the bound pipeline needs that the game has not bound
  std::uint32_t nulls = 0;     // holding a stand-in
  std::uint32_t reported = 0;  // of `watch`, counted already
  std::uint32_t odd = 0;       // held the game's sets for a layout that is not compatible as the pipeline was bound, and still do
  std::uint32_t held = 0;      // `game` has the game's set of these
  std::array<std::uint64_t, held_sets> kind;  // of the stand-ins
  std::array<Held, held_sets> game;
};
struct Command {
  std::atomic<VkCommandBuffer> owner{};  // the command buffer this record belongs to now
  Point points[2];                       // graphics, compute
  std::uint32_t venture_passes = 0;
  VkDevice device{};
  VkCommandPool pool{};
};
std::mutex commands_mutex;
std::unordered_map<VkCommandBuffer, Command*> commands;
std::deque<Command> command_storage;  // never shrinks: per-thread caches may still point at a record
std::vector<Command*> free_records;

std::atomic<std::uint64_t> hits{0}, guards{0};
std::atomic<bool> bound_after{false};
std::atomic<int> log_budget{64};
std::mutex notes_mutex;
std::vector<std::string> first_notes;

Point* point_of(Command& c, VkPipelineBindPoint point) {
  if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) return &c.points[0];
  if (point == VK_PIPELINE_BIND_POINT_COMPUTE) return &c.points[1];
  return nullptr;
}
void clear(Command& c) {
  for (auto& p : c.points) {  // the rest is read only where a mask says so
    p.pipeline = nullptr;
    p.sets.bound = p.watch = p.nulls = p.reported = p.odd = p.held = 0;
  }
  c.venture_passes = 0;
}
// Under commands_mutex.
Command* record_for(VkCommandBuffer command) {
  auto& slot = commands[command];
  if (!slot) {
    if (free_records.empty()) {
      slot = &command_storage.emplace_back();
    } else {
      slot = free_records.back();
      free_records.pop_back();
    }
    clear(*slot);
    slot->device = {};
    slot->pool = {};
    slot->owner.store(command, std::memory_order_release);
  }
  return slot;
}
// Under commands_mutex.
void release(std::unordered_map<VkCommandBuffer, Command*>::iterator it) {
  it->second->owner.store(VK_NULL_HANDLE, std::memory_order_release);
  free_records.push_back(it->second);
  commands.erase(it);
}
// The record of a command buffer. Only the thread recording it uses it, so a
// per-thread cache entry holds while the record still belongs to that buffer.
Command* find(VkCommandBuffer command, bool create) {
  struct Entry {
    VkCommandBuffer command{};
    Command* state{};
  };
  thread_local std::array<Entry, 4> cache;
  thread_local std::uint32_t next = 0;
  for (const auto& e : cache)
    if (e.command == command && e.state->owner.load(std::memory_order_acquire) == command) return e.state;
  std::lock_guard lock(commands_mutex);
  Command* state = nullptr;
  if (create) state = record_for(command);
  else if (auto it = commands.find(command); it != commands.end()) state = it->second;
  if (state) cache[next++ % cache.size()] = {command, state};
  return state;
}

template <class F, ProcedureName Name> F next_device(VkDevice device) {
  if (auto f = cached_layer_proc<Layer::bound_sets, Name>()) return reinterpret_cast<F>(f);
  return reinterpret_cast<F>(raw_device_proc(device, Name.value));
}
template <class F, ProcedureName Name> F next_command(VkCommandBuffer command) {
  if (auto f = cached_layer_proc<Layer::bound_sets, Name>()) return reinterpret_cast<F>(f);
  return reinterpret_cast<F>(raw_device_proc(command_device(command), Name.value));
}
template <class F> F host(VkDevice device, const char* name) {
  return reinterpret_cast<F>(raw_device_proc(device, name));
}

// Under objects_mutex (unique).
encore::StandIns& things_of(VkDevice device) {
  auto& record = devices[device];
  if (!record.things) {
    encore::StandIns::Host h;
    h.physical = device_physical(device);
    h.device = device;
    const auto families = device_queue_families(device);
    h.family = families.empty() ? 0 : families.front();
    host<PFN_vkGetDeviceQueue>(device, "vkGetDeviceQueue")(device, h.family, host_queue_index(device, h.family, 0), &h.queue);
    h.queue_mutex = gfx::queue_mutex(h.queue).get();  // the queue's, which lives as long as the device
    h.proc = [device](const char* name) { return raw_device_proc(device, name); };
    h.physical_proc = [physical = h.physical](const char* name) { return raw_physical_proc(physical, name); };
    record.things = std::make_unique<encore::StandIns>(std::move(h));
  }
  return *record.things;
}
Reads reads_of_set(const LayoutRecord& layout, std::uint32_t index) {
  Reads some;
  for (const auto& r : *layout.reads)
    if (r.set == index) some.push_back(r);
  return some;
}
// A stand-in for set `index` of `layout`, made once for each definition and kind.
VkDescriptorSet stand_in(const LayoutRecord& layout, std::uint32_t index, std::string& why) {
  const auto& set = *layout.sets[index];
  std::unique_lock lock(objects_mutex);
  auto& made = devices[layout.device].sets;
  if (const auto it = made.find(layout.kinds[index]); it != made.end()) return it->second;
  // Any live layout defined identically allocates a set compatible with this one.
  const auto alive = alive_by_hash.find({layout.device, set.hash});
  if (alive == alive_by_hash.end() || alive->second.empty()) {
    why = "the game destroyed its set layout";
    return VK_NULL_HANDLE;
  }
  Reads some;
  if (layout.reads) some = reads_of_set(layout, index);
  const auto result =
      things_of(layout.device).set(alive->second.front(), set.pool_flags, set.bindings, layout.reads ? &some : nullptr, why);
  if (result) made[layout.kinds[index]] = result;
  return result;
}
// Binds or pushes a stand-in at set `index` of `layout` on `point`.
bool guard(VkCommandBuffer command, VkPipelineBindPoint point, const LayoutRecord& layout, std::uint32_t index,
           std::string& why) {
  const auto& set = layout.sets[index];
  if (!set) {
    why = "its set layout was not seen created";
    return false;
  }
  if (!layout.lives()) {
    why = "the game destroyed the pipeline layout";
    return false;
  }
  if (!set->poolable) {
    why = "its set layout holds inline uniform blocks, acceleration structures, mutable descriptors or descriptor buffer "
          "bindings";
    return false;
  }
  if (set->push) {
    thread_local encore::StandIns::Infos infos;
    Reads some;
    if (layout.reads) some = reads_of_set(layout, index);
    {
      std::unique_lock lock(objects_mutex);
      if (!things_of(layout.device).writes(set->bindings, layout.reads ? &some : nullptr, VK_NULL_HANDLE, infos, why)) return false;
    }
    if (!infos.writes.empty())
      next_command<PFN_vkCmdPushDescriptorSet, "vkCmdPushDescriptorSet">(command)(
          command, point, layout.handle, index, std::uint32_t(infos.writes.size()), infos.writes.data());
    return true;
  }
  auto target = layout.stand_ins[index].load(std::memory_order_acquire);
  if (!target) {
    target = stand_in(layout, index, why);
    if (!target) return false;
    layout.stand_ins[index].store(target, std::memory_order_release);
  }
  thread_local std::vector<std::uint32_t> offsets;
  offsets.assign(set->dynamic, 0);
  next_command<PFN_vkCmdBindDescriptorSets, "vkCmdBindDescriptorSets">(command)(
      command, point, layout.handle, index, 1, &target, set->dynamic, offsets.data());
  return true;
}
void note(const std::string& message) {
  if (log_budget.fetch_sub(1, std::memory_order_relaxed) > 0) log::warn("vulkan", "{}", message);
  std::lock_guard lock(notes_mutex);
  if (first_notes.size() < 4) first_notes.push_back(message);
}
std::string sets_of(const LayoutRecord& layout, std::uint32_t mask) {
  std::string text;
  for (auto m = mask; m; m &= m - 1) {
    const auto i = std::uint32_t(std::countr_zero(m));
    Reads some;
    if (layout.reads) some = reads_of_set(layout, i);
    text += std::format("{}set {} ({})", text.empty() ? "" : ", ", i,
                        layout.sets[i] ? encore::describe(layout.sets[i]->bindings, layout.reads ? &some : nullptr) : "unknown");
  }
  return text;
}
std::string pipeline_name(const Point& p, VkPipelineBindPoint point) {
  return std::format("{} pipeline {:#x} (layout {:#x}{})", point == VK_PIPELINE_BIND_POINT_COMPUTE ? "Compute" : "Graphics",
                     reinterpret_cast<std::uintptr_t>(p.handle), reinterpret_cast<std::uintptr_t>(p.pipeline->handle),
                     p.pipeline->reads ? "" : ", its shaders could not be read");
}
// Stand-ins for the sets that the bound pipeline's shaders read and that hold nothing.
void guard_missing(VkCommandBuffer command, Point& p, VkPipelineBindPoint point) {
  if (!p.pipeline) return;
  const auto& layout = *p.pipeline;
  p.watch |= layout.shape.required & (~p.sets.bound | p.nulls);
  auto missing = layout.shape.required & ~p.sets.bound;
  // a stand-in for another pipeline, whose shaders took the set for something else
  for (auto m = layout.shape.required & p.nulls; m; m &= m - 1) {
    const auto i = std::uint32_t(std::countr_zero(m));
    if (i >= held_sets || p.kind[i] != layout.kinds[i] || p.sets.compat[i] != layout.shape.prefix[i]) missing |= 1u << i;
  }
  missing &= ~layout.unguardable.load(std::memory_order_relaxed);
  if (!missing || mode() != Mode::guard) return;
  std::uint32_t done = 0;
  for (auto m = missing; m; m &= m - 1) {
    const auto index = std::uint32_t(std::countr_zero(m));
    std::string why;
    if (guard(command, point, layout, index, why)) {
      p.sets.bind(&layout.shape, index, 1);
      p.nulls |= 1u << index;
      p.held &= ~(1u << index);
      if (index < held_sets) p.kind[index] = layout.kinds[index];
      done |= 1u << index;
      guards.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    layout.unguardable.fetch_or(1u << index, std::memory_order_relaxed);
    note(std::format("{}: no stand-in for {}, if the game does not bind it: {}", pipeline_name(p, point), sets_of(layout, 1u << index), why));
  }
  // The game's sets above the first one just bound: the same ones again (struct Held).
  if (!done) return;
  for (auto m = p.held & ~done & ~((2u << std::countr_zero(done)) - 1); m; m &= m - 1) {
    const auto i = std::uint32_t(std::countr_zero(m));
    if (p.sets.compat[i] != layout.shape.prefix[i] || p.game[i].offsets > Held::most_offsets) continue;
    next_command<PFN_vkCmdBindDescriptorSets, "vkCmdBindDescriptorSets">(command)(
        command, point, layout.handle, i, 1, &p.game[i].set, p.game[i].offsets, p.game[i].offset.data());
  }
}
// The bound pipeline is left: what it was used without, up to now. Counted once each in a command buffer, logged once for all pipelines of
// one layout whose shaders read alike. Draws are not hooked, so "used" is a guess: a pipeline that drew nothing is named too.
void count_unbound(const Command& c, Point& p, VkPipelineBindPoint point, const char* until) {
  if (!p.pipeline) return;
  const auto& layout = *p.pipeline;
  if (const auto unbound = p.watch & layout.shape.required) {
    hits.fetch_add(std::popcount(unbound & ~p.reported), std::memory_order_relaxed);
    p.reported |= unbound;
    if (!layout.logged.exchange(true, std::memory_order_relaxed))
      note(std::format("{} reads {}, which the game had not bound up to {}{}: {}", pipeline_name(p, point), sets_of(layout, unbound), until,
                       point == VK_PIPELINE_BIND_POINT_COMPUTE && c.venture_passes ? " (after a compute pass of the engine's own)" : "",
                       (unbound & ~p.nulls) ? "nothing is there" : "stand-ins are there"));
  }
  static std::atomic<int> lines{16};  // of the budget, so that the ones above are not lost behind these
  if (p.odd && !layout.logged_incompatible.exchange(true) && lines.fetch_sub(1) > 0)
    note(std::format("{} reads {}, bound by the game for a pipeline layout that is not compatible, up to {}: left as it is",
                     pipeline_name(p, point), sets_of(layout, p.odd), until));
}

void release_device(VkDevice device) {
  {
    // Buffers of the device that were never freed.
    std::lock_guard lock(commands_mutex);
    for (auto it = commands.begin(); it != commands.end();) {
      auto next = std::next(it);
      if (it->second->device == device) release(it);
      it = next;
    }
  }
  const auto of_device = [&](const LayoutRecord* r) { return r->device == device; };
  pipelines.erase_if(of_device);
  pipeline_layouts.erase_if(of_device);
  std::unique_ptr<encore::StandIns> things;
  {
    std::unique_lock lock(objects_mutex);
    std::erase_if(set_layouts, [&](const auto& e) { return e.second->device == device; });
    std::erase_if(alive_by_hash, [&](const auto& e) { return e.first.first == device; });
    std::erase_if(shaders, [&](const auto& e) { return e.first.first == device; });
    std::erase_if(converting_samplers, [&](const auto& e) { return e.first == device; });
    if (auto it = devices.find(device); it != devices.end()) {
      things = std::move(it->second.things);
      devices.erase(it);
    }
  }
}
void hook_release() {
  static std::once_flag once;
  std::call_once(once, [] { add_device_release_hook(release_device); });
}

VkResult VKAPI_CALL create_set_layout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* info,
                                      const VkAllocationCallbacks* alloc, VkDescriptorSetLayout* out) {
  const auto result =
      next_device<PFN_vkCreateDescriptorSetLayout, "vkCreateDescriptorSetLayout">(device)(device, info, alloc, out);
  if (result != VK_SUCCESS || !info || !out) return result;
  hook_release();
  auto record = std::make_shared<SetRecord>();
  record->device = device;
  record->hash = set_layout_hash(*info);
  record->push = (info->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT) != 0;
  record->poolable = !(info->flags & (VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT |
                                      VK_DESCRIPTOR_SET_LAYOUT_CREATE_HOST_ONLY_POOL_BIT_EXT));
  if (info->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT)
    record->pool_flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
  const VkDescriptorBindingFlags* flags = nullptr;
  for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next; next = next->pNext)
    if (next->sType == VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO) {
      const auto& f = *reinterpret_cast<const VkDescriptorSetLayoutBindingFlagsCreateInfo*>(next);
      if (f.bindingCount == info->bindingCount) flags = f.pBindingFlags;
    }
  std::unique_lock lock(objects_mutex);
  for (std::uint32_t i = 0; info->pBindings && i < info->bindingCount; ++i) {
    const auto& b = info->pBindings[i];
    if (!b.descriptorCount) continue;
    record->used = true;
    switch (b.descriptorType) {
      case VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK:
      case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
      case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_NV:
      case VK_DESCRIPTOR_TYPE_MUTABLE_EXT:
        record->poolable = false;
        break;
      case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
      case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
        record->dynamic += b.descriptorCount;
        break;
      default: break;
    }
    encore::SetBinding kept{b.binding, b.descriptorType, b.descriptorCount};
    kept.variable = flags && (flags[i] & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT);
    if (b.pImmutableSamplers &&
        (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER || b.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)) {
      kept.immutable = true;
      for (std::uint32_t j = 0; j < b.descriptorCount && !converting_samplers.empty(); ++j)
        kept.converts |= converting_samplers.contains({device, b.pImmutableSamplers[j]});
    }
    record->bindings.push_back(kept);
  }
  alive_by_hash[{device, record->hash}].push_back(*out);
  set_layouts[*out] = std::move(record);
  return result;
}
void VKAPI_CALL destroy_set_layout(VkDevice device, VkDescriptorSetLayout layout, const VkAllocationCallbacks* alloc) {
  if (layout) {
    std::unique_lock lock(objects_mutex);
    if (auto it = set_layouts.find(layout); it != set_layouts.end()) {
      if (auto alive = alive_by_hash.find({device, it->second->hash}); alive != alive_by_hash.end()) {
        std::erase(alive->second, layout);
        if (alive->second.empty()) alive_by_hash.erase(alive);
      }
      set_layouts.erase(it);
    }
  }
  next_device<PFN_vkDestroyDescriptorSetLayout, "vkDestroyDescriptorSetLayout">(device)(device, layout, alloc);
}
VkResult VKAPI_CALL create_pipeline_layout(VkDevice device, const VkPipelineLayoutCreateInfo* info,
                                           const VkAllocationCallbacks* alloc, VkPipelineLayout* out) {
  const auto result =
      next_device<PFN_vkCreatePipelineLayout, "vkCreatePipelineLayout">(device)(device, info, alloc, out);
  if (result != VK_SUCCESS || !info || !out) return result;
  hook_release();
  auto record = std::make_unique<LayoutRecord>();
  record->device = device;
  record->handle = *out;
  std::vector<SetLayoutShape> shapes(std::min(info->pSetLayouts ? info->setLayoutCount : 0u, max_tracked_sets));
  {
    std::shared_lock lock(objects_mutex);
    for (std::uint32_t i = 0; i < shapes.size(); ++i) {
      const auto it = info->pSetLayouts[i] ? set_layouts.find(info->pSetLayouts[i]) : set_layouts.end();
      if (it == set_layouts.end()) {
        // Unknown or VK_NULL_HANDLE (independent sets): never required.
        shapes[i].hash = reinterpret_cast<std::uint64_t>(info->pSetLayouts[i]);
        continue;
      }
      record->sets[i] = it->second;
      shapes[i] = {it->second->hash, it->second->used, it->second->push};
    }
  }
  record->shape = pipeline_layout_shape(
      shapes, std::span(info->pPushConstantRanges, info->pPushConstantRanges ? info->pushConstantRangeCount : 0));
  for (std::uint32_t i = 0; i < shapes.size(); ++i) record->kinds[i] = shapes[i].hash;
  const auto* published = record.get();
  {
    std::unique_lock lock(objects_mutex);
    devices[device].layouts.push_back(std::move(record));
  }
  pipeline_layouts.insert(key_of(*out), published);
  return result;
}
void VKAPI_CALL destroy_pipeline_layout(VkDevice device, VkPipelineLayout layout, const VkAllocationCallbacks* alloc) {
  if (layout) {
    if (const auto* record = pipeline_layouts.find(key_of(layout)))
      record->alive.store(false, std::memory_order_relaxed);
    pipeline_layouts.erase(key_of(layout));
  }
  next_device<PFN_vkDestroyPipelineLayout, "vkDestroyPipelineLayout">(device)(device, layout, alloc);
}
VkResult VKAPI_CALL create_shader(VkDevice device, const VkShaderModuleCreateInfo* info, const VkAllocationCallbacks* alloc,
                                  VkShaderModule* out) {
  const auto result =
      next_device<PFN_vkCreateShaderModule, "vkCreateShaderModule">(device)(device, info, alloc, out);
  if (result != VK_SUCCESS || !info || !out || !info->pCode) return result;
  hook_release();
  auto reads = encore::shader_reads({info->pCode, info->codeSize / 4});
  std::unique_lock lock(objects_mutex);
  if (reads) shaders[{device, *out}] = std::make_shared<const Reads>(std::move(*reads));
  else shaders.erase({device, *out});
  return result;
}
void VKAPI_CALL destroy_shader(VkDevice device, VkShaderModule module, const VkAllocationCallbacks* alloc) {
  if (module) {
    std::unique_lock lock(objects_mutex);
    shaders.erase({device, module});
  }
  next_device<PFN_vkDestroyShaderModule, "vkDestroyShaderModule">(device)(device, module, alloc);
}
VkResult VKAPI_CALL create_sampler(VkDevice device, const VkSamplerCreateInfo* info, const VkAllocationCallbacks* alloc, VkSampler* out) {
  const auto result = next_device<PFN_vkCreateSampler, "vkCreateSampler">(device)(device, info, alloc, out);
  if (result != VK_SUCCESS || !info || !out) return result;
  bool converts = false;
  for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next; next = next->pNext)
    converts |= next->sType == VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO;
  std::unique_lock lock(objects_mutex);
  if (converts) converting_samplers.insert({device, *out});
  else if (!converting_samplers.empty()) converting_samplers.erase({device, *out});  // a handle used again
  return result;
}
// Under objects_mutex (unique): the record of `layout` as pipelines whose shaders read `reads` see it.
const LayoutRecord* seen_by(const LayoutRecord* layout, const Reads& reads) {
  std::uint64_t h = reads.size();
  std::array<std::uint64_t, max_tracked_sets> kinds = layout->kinds;
  std::uint32_t used = 0;
  for (const auto& r : reads) {
    const auto kind = mix(mix(r.set, r.binding), std::uint64_t(r.dim) | std::uint64_t(r.number) << 8 | std::uint64_t(r.layered) << 16 |
                                                     std::uint64_t(r.multisampled) << 17 | std::uint64_t(r.depth) << 18 | std::uint64_t(r.format) << 24);
    h = mix(h, kind);
    if (r.set >= max_tracked_sets) continue;
    used |= 1u << r.set;
    kinds[r.set] = mix(kinds[r.set], mix(kind, r.set + 1));
  }
  auto& device = devices[layout->device];
  auto& known = device.by_reads[{layout, h}];
  for (const auto* k : known)
    if (*k->reads == reads) return k;
  auto record = std::make_unique<LayoutRecord>();
  record->device = layout->device;
  record->handle = layout->handle;
  record->base = layout;
  record->reads = std::make_shared<const Reads>(reads);
  record->shape = layout->shape;
  record->shape.required &= used;
  record->kinds = kinds;
  record->sets = layout->sets;
  known.push_back(record.get());
  device.layouts.push_back(std::move(record));
  return known.back();
}
template <class Info> void record_pipelines(VkDevice device, std::uint32_t count, const Info* infos, const VkPipeline* out) {
  if (!infos || !out) return;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (!out[i]) continue;
    const auto* layout = pipeline_layouts.find(key_of(infos[i].layout));
    if (!layout) {
      pipelines.erase(key_of(out[i]));
      continue;
    }
    std::span<const VkPipelineShaderStageCreateInfo> stages;
    if constexpr (std::is_same_v<Info, VkComputePipelineCreateInfo>) stages = std::span(&infos[i].stage, 1);
    else stages = std::span(infos[i].pStages, infos[i].pStages ? infos[i].stageCount : 0);
    std::unique_lock lock(objects_mutex);
    Reads reads;
    bool known = !stages.empty();
    for (const auto& stage : stages) {
      const auto shader = shaders.find({device, stage.module});
      known = known && stage.module && shader != shaders.end();
      if (known) reads = encore::reads_of_both(reads, *shader->second);
    }
    if (known) layout = seen_by(layout, reads);
    lock.unlock();
    pipelines.insert(key_of(out[i]), layout);
  }
}
VkResult VKAPI_CALL create_graphics(VkDevice device, VkPipelineCache cache, std::uint32_t count,
                                    const VkGraphicsPipelineCreateInfo* infos, const VkAllocationCallbacks* alloc,
                                    VkPipeline* out) {
  const auto result = next_device<PFN_vkCreateGraphicsPipelines, "vkCreateGraphicsPipelines">(device)(
      device, cache, count, infos, alloc, out);
  if (result >= VK_SUCCESS) record_pipelines(device, count, infos, out);
  return result;
}
VkResult VKAPI_CALL create_compute(VkDevice device, VkPipelineCache cache, std::uint32_t count,
                                   const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* alloc,
                                   VkPipeline* out) {
  const auto result = next_device<PFN_vkCreateComputePipelines, "vkCreateComputePipelines">(device)(
      device, cache, count, infos, alloc, out);
  if (result >= VK_SUCCESS) record_pipelines(device, count, infos, out);
  return result;
}
void VKAPI_CALL destroy_pipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* alloc) {
  if (pipeline) pipelines.erase(key_of(pipeline));
  next_device<PFN_vkDestroyPipeline, "vkDestroyPipeline">(device)(device, pipeline, alloc);
}
VkResult VKAPI_CALL create_template(VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* info,
                                    const VkAllocationCallbacks* alloc, VkDescriptorUpdateTemplate* out) {
  const auto result = next_device<PFN_vkCreateDescriptorUpdateTemplate, "vkCreateDescriptorUpdateTemplate">(device)(
      device, info, alloc, out);
  if (result == VK_SUCCESS && info && out &&
      info->templateType == VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS) {
    std::unique_lock lock(objects_mutex);
    push_templates[*out] = info->pipelineBindPoint;
  }
  return result;
}
void VKAPI_CALL destroy_template(VkDevice device, VkDescriptorUpdateTemplate t, const VkAllocationCallbacks* alloc) {
  if (t) {
    std::unique_lock lock(objects_mutex);
    push_templates.erase(t);
  }
  next_device<PFN_vkDestroyDescriptorUpdateTemplate, "vkDestroyDescriptorUpdateTemplate">(device)(device, t, alloc);
}
VkPipelineBindPoint template_point(VkDescriptorUpdateTemplate t) {
  std::shared_lock lock(objects_mutex);
  const auto it = push_templates.find(t);
  return it == push_templates.end() ? VK_PIPELINE_BIND_POINT_MAX_ENUM : it->second;
}

VkResult VKAPI_CALL allocate_commands(VkDevice device, const VkCommandBufferAllocateInfo* info,
                                      VkCommandBuffer* out) {
  const auto result =
      next_device<PFN_vkAllocateCommandBuffers, "vkAllocateCommandBuffers">(device)(device, info, out);
  if (result != VK_SUCCESS || !info || !out) return result;
  std::lock_guard lock(commands_mutex);
  for (std::uint32_t i = 0; i < info->commandBufferCount; ++i) {
    auto* state = record_for(out[i]);
    clear(*state);
    state->device = device;
    state->pool = info->commandPool;
  }
  return result;
}
void VKAPI_CALL free_commands(VkDevice device, VkCommandPool pool, std::uint32_t count,
                              const VkCommandBuffer* buffers) {
  {
    std::lock_guard lock(commands_mutex);
    for (std::uint32_t i = 0; buffers && i < count; ++i)
      if (auto it = buffers[i] ? commands.find(buffers[i]) : commands.end(); it != commands.end()) release(it);
  }
  next_device<PFN_vkFreeCommandBuffers, "vkFreeCommandBuffers">(device)(device, pool, count, buffers);
}
void VKAPI_CALL destroy_command_pool(VkDevice device, VkCommandPool pool, const VkAllocationCallbacks* alloc) {
  if (pool) {
    std::lock_guard lock(commands_mutex);
    for (auto it = commands.begin(); it != commands.end();) {
      auto next = std::next(it);
      if (it->second->pool == pool) release(it);
      it = next;
    }
  }
  next_device<PFN_vkDestroyCommandPool, "vkDestroyCommandPool">(device)(device, pool, alloc);
}
VkResult VKAPI_CALL begin(VkCommandBuffer command, const VkCommandBufferBeginInfo* info) {
  const auto result = next_command<PFN_vkBeginCommandBuffer, "vkBeginCommandBuffer">(command)(command, info);
  if (result == VK_SUCCESS) clear(*find(command, true));
  return result;
}
VkResult VKAPI_CALL end(VkCommandBuffer command) {
  if (auto* state = find(command, false)) {
    count_unbound(*state, state->points[0], VK_PIPELINE_BIND_POINT_GRAPHICS, "the end of the recording");
    count_unbound(*state, state->points[1], VK_PIPELINE_BIND_POINT_COMPUTE, "the end of the recording");
  }
  return next_command<PFN_vkEndCommandBuffer, "vkEndCommandBuffer">(command)(command);
}
void VKAPI_CALL bind_pipeline(VkCommandBuffer command, VkPipelineBindPoint point, VkPipeline pipeline) {
  next_command<PFN_vkCmdBindPipeline, "vkCmdBindPipeline">(command)(command, point, pipeline);
  if (point != VK_PIPELINE_BIND_POINT_GRAPHICS && point != VK_PIPELINE_BIND_POINT_COMPUTE) return;
  const auto* record = pipelines.find(key_of(pipeline));
  auto* state = find(command, true);
  auto* p = point_of(*state, point);
  if (p->pipeline == record) return;
  count_unbound(*state, *p, point, "the next pipeline");
  p->pipeline = record;
  p->handle = pipeline;
  p->odd = record && !record->logged_incompatible.load(std::memory_order_relaxed)
               ? p->sets.unmet(record->shape).incompatible & ~p->nulls : 0;
  guard_missing(command, *p, point);
}
// The game bound or pushed sets [first, first + count) with `layout`.
void bound(VkCommandBuffer command, VkPipelineBindPoint point, VkPipelineLayout layout, std::uint32_t first,
           std::uint32_t count, const VkDescriptorSet* sets = nullptr, std::uint32_t dynamic_count = 0,
           const std::uint32_t* dynamic = nullptr) {
  auto* p = point_of(*find(command, true), point);
  if (!p || !count || first >= max_tracked_sets) return;
  const auto* record = pipeline_layouts.find(key_of(layout));
  const auto* shape = record ? &record->shape : nullptr;
  const auto last = std::uint32_t(std::min<std::uint64_t>(std::uint64_t(first) + count, max_tracked_sets)) - 1;
  // Stand-ins that this bind makes invalid (Vulkan, "Pipeline Layout Compatibility"): those below that are not compatible with
  // `layout`, and all above unless the last index bound here held something compatible.
  std::uint32_t disturbed = 0;
  if (shape && p->nulls) {
    const bool keeps_above = last < shape->count && (p->sets.bound >> last & 1) && p->sets.compat[last] == shape->prefix[last];
    for (auto m = p->nulls; m; m &= m - 1) {
      const auto i = std::uint32_t(std::countr_zero(m));
      if (i < first ? p->sets.compat[i] != shape->prefix[i] : i > last && !keeps_above) disturbed |= 1u << i;
    }
  }
  std::uint32_t mask = 0, at = 0;
  for (std::uint32_t i = first; i <= last; ++i) {
    const auto offsets = sets && record && record->sets[i] ? record->sets[i]->dynamic : 0;
    if (!sets || sets[i - first]) {
      p->sets.bind(shape, i, 1);
      mask |= 1u << i;
      if (i < held_sets) {
        p->held &= ~(1u << i);
        if (sets && record && at + offsets <= dynamic_count) {
          p->held |= 1u << i;
          auto& held = p->game[i];
          held.set = sets[i - first];
          held.offsets = offsets;
          for (std::uint32_t k = 0; k < offsets && k < Held::most_offsets; ++k) held.offset[k] = dynamic[at + k];
        }
      }
    }
    at += offsets;
  }
  if ((p->nulls & mask) && !bound_after.load(std::memory_order_relaxed) && !bound_after.exchange(true))
    log::info("vulkan", "The game binds a pipeline before its sets: they take the place of stand-ins");
  p->watch &= ~mask;
  p->nulls &= ~mask;
  p->reported &= ~mask;
  p->odd &= ~mask;
  if (!disturbed) return;
  p->sets.bound &= ~disturbed;
  p->nulls &= ~disturbed;
  // Again for the pipeline that is bound, if these sets are for it; if they are for the next one, that one's bind sees to it.
  if (p->pipeline && last < p->pipeline->shape.count && last < shape->count && shape->prefix[last] == p->pipeline->shape.prefix[last])
    guard_missing(command, *p, point);
}
template <class F> void for_stage_points(VkShaderStageFlags stages, F&& f) {
  if (stages & (VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT))
    f(VK_PIPELINE_BIND_POINT_GRAPHICS);
  if (stages & VK_SHADER_STAGE_COMPUTE_BIT) f(VK_PIPELINE_BIND_POINT_COMPUTE);
}
void VKAPI_CALL bind_sets(VkCommandBuffer command, VkPipelineBindPoint point, VkPipelineLayout layout,
                          std::uint32_t first, std::uint32_t count, const VkDescriptorSet* sets,
                          std::uint32_t dynamic_count, const std::uint32_t* dynamic) {
  next_command<PFN_vkCmdBindDescriptorSets, "vkCmdBindDescriptorSets">(command)(
      command, point, layout, first, count, sets, dynamic_count, dynamic);
  if (sets) bound(command, point, layout, first, count, sets, dynamic_count, dynamic);
}
void VKAPI_CALL bind_sets2(VkCommandBuffer command, const VkBindDescriptorSetsInfo* info) {
  next_command<PFN_vkCmdBindDescriptorSets2, "vkCmdBindDescriptorSets2">(command)(command, info);
  if (info && info->pDescriptorSets)
    for_stage_points(info->stageFlags, [&](VkPipelineBindPoint point) {
      bound(command, point, info->layout, info->firstSet, info->descriptorSetCount, info->pDescriptorSets, info->dynamicOffsetCount,
            info->pDynamicOffsets);
    });
}
void VKAPI_CALL push_descriptors(VkCommandBuffer command, VkPipelineBindPoint point, VkPipelineLayout layout,
                                 std::uint32_t set, std::uint32_t count, const VkWriteDescriptorSet* writes) {
  next_command<PFN_vkCmdPushDescriptorSet, "vkCmdPushDescriptorSet">(command)(command, point, layout, set, count,
                                                                             writes);
  bound(command, point, layout, set, 1);
}
void VKAPI_CALL push_descriptors2(VkCommandBuffer command, const VkPushDescriptorSetInfo* info) {
  next_command<PFN_vkCmdPushDescriptorSet2, "vkCmdPushDescriptorSet2">(command)(command, info);
  if (info)
    for_stage_points(info->stageFlags,
                     [&](VkPipelineBindPoint point) { bound(command, point, info->layout, info->set, 1); });
}
void VKAPI_CALL push_template(VkCommandBuffer command, VkDescriptorUpdateTemplate t, VkPipelineLayout layout,
                              std::uint32_t set, const void* data) {
  next_command<PFN_vkCmdPushDescriptorSetWithTemplate, "vkCmdPushDescriptorSetWithTemplate">(command)(
      command, t, layout, set, data);
  bound(command, template_point(t), layout, set, 1);
}
void VKAPI_CALL push_template2(VkCommandBuffer command, const VkPushDescriptorSetWithTemplateInfo* info) {
  next_command<PFN_vkCmdPushDescriptorSetWithTemplate2, "vkCmdPushDescriptorSetWithTemplate2">(command)(command,
                                                                                                         info);
  if (info) bound(command, template_point(info->descriptorUpdateTemplate), info->layout, info->set, 1);
}
}  // namespace

void note_venture_compute_pass(VkCommandBuffer command) {
  if (mode() == Mode::off) return;
  if (auto* state = find(command, false)) ++state->venture_passes;
}
std::vector<std::string> bound_sets_fault_notes() {
  if (mode() == Mode::off) return {"the unbound descriptor set check is off (VENTURE_VULKAN_UNBOUND_SETS=0)"};
  const auto h = hits.load(std::memory_order_relaxed);
  if (!h)
    return {"no pipeline so far was used without a set that its shaders read"};
  std::vector<std::string> notes{std::format("{} times a pipeline was used without a set that its shaders read; {} "
                                             "stand-ins were bound",
                                             h, guards.load(std::memory_order_relaxed))};
  std::lock_guard lock(notes_mutex);
  notes.insert(notes.end(), first_notes.begin(), first_notes.end());
  return notes;
}
PFN_vkVoidFunction bound_sets_proc(std::string_view name) {
  if (mode() == Mode::off) return nullptr;
#define FN(command, function) \
  if (name == #command) return reinterpret_cast<PFN_vkVoidFunction>(function)
  FN(vkCreateDescriptorSetLayout, create_set_layout);
  FN(vkDestroyDescriptorSetLayout, destroy_set_layout);
  FN(vkCreateShaderModule, create_shader);
  FN(vkDestroyShaderModule, destroy_shader);
  FN(vkCreateSampler, create_sampler);
  FN(vkCreatePipelineLayout, create_pipeline_layout);
  FN(vkDestroyPipelineLayout, destroy_pipeline_layout);
  FN(vkCreateGraphicsPipelines, create_graphics);
  FN(vkCreateComputePipelines, create_compute);
  FN(vkDestroyPipeline, destroy_pipeline);
  FN(vkCreateDescriptorUpdateTemplate, create_template);
  FN(vkDestroyDescriptorUpdateTemplate, destroy_template);
  FN(vkAllocateCommandBuffers, allocate_commands);
  FN(vkFreeCommandBuffers, free_commands);
  FN(vkDestroyCommandPool, destroy_command_pool);
  FN(vkBeginCommandBuffer, begin);
  FN(vkEndCommandBuffer, end);
  FN(vkCmdBindPipeline, bind_pipeline);
  FN(vkCmdBindDescriptorSets, bind_sets);
  FN(vkCmdBindDescriptorSets2, bind_sets2);
  FN(vkCmdPushDescriptorSet, push_descriptors);
  FN(vkCmdPushDescriptorSet2, push_descriptors2);
  FN(vkCmdPushDescriptorSetWithTemplate, push_template);
  FN(vkCmdPushDescriptorSetWithTemplate2, push_template2);
#undef FN
  return nullptr;
}
}  // namespace venture::vulkan
