// SPDX-License-Identifier: LGPL-2.1-only WITH AdditionRef-Terni-linking-exception
// Copyright (C) 2026 Rafał Zając
// A start or a tick that fails leaves no Vulkan object behind. This program defines the Vulkan
// functions below itself, so the library linked into it calls these: they count what is alive,
// make one call after another fail, and pass the rest on to the driver. It needs no validation
// layer, and under one it stays valid Vulkan (a call that is made to fail never reaches it).
// A Vulkan function new to src/ that makes an object or can fail needs a wrapper here.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "terni/compute_runner.hpp"
#include "terni/game.hpp"
#include "terni/vk_context.hpp"

using namespace terni;

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

namespace {

VkInstance the_instance = VK_NULL_HANDLE;
VkDevice the_device = VK_NULL_HANDLE;

// ---- the call that fails
int calls = 0, fail_at = 0;  // the fail_at-th call that can fail does; 0: none
const char* fail_only = nullptr;  // count only calls of this function
VkResult fail_with = VK_SUCCESS;
const char* failed_call = nullptr;  // the one that did
bool fails(const char* name) {
    if (failed_call && fail_with == VK_ERROR_DEVICE_LOST) return true;  // it stays lost
    if (fail_only && std::strcmp(name, fail_only) != 0) return false;
    if (++calls != fail_at) return false;
    failed_call = name;
    return true;
}

// ---- what is alive
std::multiset<std::pair<std::string, uint64_t>> alive;
std::set<std::string> problems;
bool busy = false;  // work was submitted and not waited for
int buffers_made = 0;

template <class T>
uint64_t id(T handle) {
    uint64_t out = 0;
    static_assert(sizeof handle <= sizeof out);
    std::memcpy(&out, &handle, sizeof handle);
    return out;
}
// Whether to pass a destroy call on: not one for a handle that does not exist.
template <class T>
bool gone(const char* kind, T handle) {
    if (handle == VK_NULL_HANDLE) return false;
    if (const auto it = alive.find({kind, id(handle)}); it != alive.end()) {
        alive.erase(it);
        return true;
    }
    problems.insert(std::string("destroyed a ") + kind + " that does not exist");
    return false;
}
void none_left(const char* owner, const std::set<std::string>& but) {
    for (const auto& [kind, handle] : alive)
        if (!but.contains(kind)) problems.insert(kind + " outlives its " + owner);
}

template <class F>
F real(const char* name) {
    return reinterpret_cast<F>(vkGetDeviceProcAddr(the_device, name));
}
template <class F>
F real_instance(VkInstance instance, const char* name) {
    return reinterpret_cast<F>(vkGetInstanceProcAddr(instance, name));
}
// A call that fails leaves its results undefined.
template <class T>
VkResult fail(T* out) {
    std::memset(static_cast<void*>(out), 0xAB, sizeof *out);
    return fail_with;
}

}  // namespace

// ---- the instance and the device
VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* a,
                                                VkInstance* out) {
    if (fails("vkCreateInstance")) return fail(out);
    const VkResult r = real_instance<PFN_vkCreateInstance>(VK_NULL_HANDLE, "vkCreateInstance")(ci, a, out);
    if (r == VK_SUCCESS) alive.insert({"instance", id(*out)}), the_instance = *out;
    return r;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* a) {
    if (!gone("instance", instance)) return;
    none_left("instance", {"instance"});
    real_instance<PFN_vkDestroyInstance>(instance, "vkDestroyInstance")(instance, a);
}
VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance instance, uint32_t* n, VkPhysicalDevice* out) {
    if (fails("vkEnumeratePhysicalDevices")) return fail_with;
    return real_instance<PFN_vkEnumeratePhysicalDevices>(instance, "vkEnumeratePhysicalDevices")(instance, n, out);
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo* ci,
                                              const VkAllocationCallbacks* a, VkDevice* out) {
    if (fails("vkCreateDevice")) return fail(out);
    const VkResult r = real_instance<PFN_vkCreateDevice>(the_instance, "vkCreateDevice")(pd, ci, a, out);
    if (r == VK_SUCCESS) alive.insert({"device", id(*out)}), the_device = *out;
    return r;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice d, const VkAllocationCallbacks* a) {
    if (!gone("device", d)) return;
    none_left("device", {"instance", "device"});
    real<PFN_vkDestroyDevice>("vkDestroyDevice")(d, a);
}

// ---- what a device makes
#define CREATE(Name, Info, Handle, kind)                                                                        \
    VKAPI_ATTR VkResult VKAPI_CALL Name(VkDevice d, const Info* ci, const VkAllocationCallbacks* a, Handle* out) { \
        if (fails(#Name)) return fail(out);                                                                     \
        const VkResult r = real<PFN_##Name>(#Name)(d, ci, a, out);                                              \
        if (r == VK_SUCCESS) alive.insert({kind, id(*out)});                                                    \
        if (r == VK_SUCCESS) buffers_made += std::strcmp(kind, "buffer") == 0;                                  \
        return r;                                                                                               \
    }
#define DESTROY(Name, Handle, kind)                                                             \
    VKAPI_ATTR void VKAPI_CALL Name(VkDevice d, Handle handle, const VkAllocationCallbacks* a) { \
        if (!gone(kind, handle)) return;                                                        \
        if (busy) problems.insert("destroyed a " kind " that the device may still use");        \
        real<PFN_##Name>(#Name)(d, handle, a);                                                  \
    }
CREATE(vkCreateCommandPool, VkCommandPoolCreateInfo, VkCommandPool, "command pool")
DESTROY(vkDestroyCommandPool, VkCommandPool, "command pool")
CREATE(vkCreateFence, VkFenceCreateInfo, VkFence, "fence")
DESTROY(vkDestroyFence, VkFence, "fence")
CREATE(vkCreateBuffer, VkBufferCreateInfo, VkBuffer, "buffer")
DESTROY(vkDestroyBuffer, VkBuffer, "buffer")
CREATE(vkAllocateMemory, VkMemoryAllocateInfo, VkDeviceMemory, "memory")
DESTROY(vkFreeMemory, VkDeviceMemory, "memory")
CREATE(vkCreateShaderModule, VkShaderModuleCreateInfo, VkShaderModule, "shader module")
DESTROY(vkDestroyShaderModule, VkShaderModule, "shader module")
CREATE(vkCreateDescriptorSetLayout, VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout, "descriptor set layout")
DESTROY(vkDestroyDescriptorSetLayout, VkDescriptorSetLayout, "descriptor set layout")
CREATE(vkCreateDescriptorPool, VkDescriptorPoolCreateInfo, VkDescriptorPool, "descriptor pool")
DESTROY(vkDestroyDescriptorPool, VkDescriptorPool, "descriptor pool")
CREATE(vkCreatePipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout, "pipeline layout")
DESTROY(vkDestroyPipelineLayout, VkPipelineLayout, "pipeline layout")
CREATE(vkCreateQueryPool, VkQueryPoolCreateInfo, VkQueryPool, "query pool")
DESTROY(vkDestroyQueryPool, VkQueryPool, "query pool")
DESTROY(vkDestroyPipeline, VkPipeline, "pipeline")

VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice d, VkPipelineCache cache, uint32_t n,
                                                        const VkComputePipelineCreateInfo* ci,
                                                        const VkAllocationCallbacks* a, VkPipeline* out) {
    const bool failing = fails("vkCreateComputePipelines");
    const VkResult r = real<PFN_vkCreateComputePipelines>("vkCreateComputePipelines")(d, cache, n, ci, a, out);
    if (failing) {  // the last one fails, the others are made; Vulkan sets the ones that fail to null
        real<PFN_vkDestroyPipeline>("vkDestroyPipeline")(d, out[n - 1], a);
        out[n - 1] = VK_NULL_HANDLE;
    }
    for (uint32_t i = 0; i < n; ++i)
        if (out[i]) alive.insert({"pipeline", id(out[i])});
    return failing ? fail_with : r;
}

// ---- calls that can fail after something was made (their objects go with the pool or the memory)
VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize offset) {
    if (fails("vkBindBufferMemory")) return fail_with;
    return real<PFN_vkBindBufferMemory>("vkBindBufferMemory")(d, b, m, offset);
}
VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice d, VkDeviceMemory m, VkDeviceSize offset, VkDeviceSize size,
                                           VkMemoryMapFlags flags, void** out) {
    if (fails("vkMapMemory")) return fail(out);
    const VkResult r = real<PFN_vkMapMemory>("vkMapMemory")(d, m, offset, size, flags, out);
    if (r == VK_SUCCESS) alive.insert({"mapping", id(m)});
    return r;
}
VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice d, VkDeviceMemory m) {
    if (gone("mapping", m)) real<PFN_vkUnmapMemory>("vkUnmapMemory")(d, m);
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice d, const VkDescriptorSetAllocateInfo* ai,
                                                        VkDescriptorSet* out) {
    if (fails("vkAllocateDescriptorSets")) return fail(out);
    return real<PFN_vkAllocateDescriptorSets>("vkAllocateDescriptorSets")(d, ai, out);
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo* ai,
                                                        VkCommandBuffer* out) {
    if (fails("vkAllocateCommandBuffers")) return fail(out);
    return real<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(d, ai, out);
}
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* bi) {
    if (fails("vkBeginCommandBuffer")) return fail_with;
    return real<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(cmd, bi);
}
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer cmd) {
    if (fails("vkEndCommandBuffer")) return fail_with;
    return real<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(cmd);
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2* si, VkFence fence) {
    if (fails("vkQueueSubmit2")) return fail_with;
    busy = true;
    return real<PFN_vkQueueSubmit2>("vkQueueSubmit2")(q, n, si, fence);
}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice d, uint32_t n, const VkFence* f, VkBool32 all, uint64_t timeout) {
    if (fails("vkWaitForFences")) return fail_with;
    const VkResult r = real<PFN_vkWaitForFences>("vkWaitForFences")(d, n, f, all, timeout);
    if (r == VK_SUCCESS) busy = false;
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice d, uint32_t n, const VkFence* f) {
    if (fails("vkResetFences")) return fail_with;
    return real<PFN_vkResetFences>("vkResetFences")(d, n, f);
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(VkDevice d, VkQueryPool pool, uint32_t first, uint32_t n, size_t size,
                                                     void* data, VkDeviceSize stride, VkQueryResultFlags flags) {
    if (fails("vkGetQueryPoolResults")) return fail_with;
    return real<PFN_vkGetQueryPoolResults>("vkGetQueryPoolResults")(d, pool, first, n, size, data, stride, flags);
}
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice d) {
    const VkResult r = real<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(d);
    busy = false;
    return failed_call && fail_with == VK_ERROR_DEVICE_LOST ? fail_with : r;
}

namespace {

// What `use` left behind when its `at`-th call that can fail did so with `result`. False if
// `use` makes fewer calls.
template <class F>
bool fails_cleanly(int at, VkResult result, F&& use) {
    calls = 0, fail_at = at, fail_with = result, failed_call = nullptr;
    busy = false;
    alive.clear();
    problems.clear();
    bool threw = false;
    try {
        use();
    } catch (const std::exception&) {
        threw = true;
    }
    for (const auto& [kind, handle] : alive) problems.insert(kind + " left behind");
    if (threw != (failed_call != nullptr)) problems.insert(threw ? "failed by itself" : "the error was lost");
    for (const auto& p : problems) std::printf("    call %d, %s: %s\n", at, failed_call ? failed_call : "none fails", p.c_str());
    CHECK(problems.empty());
    fail_at = 0;
    return std::exchange(failed_call, nullptr) != nullptr;
}

}  // namespace

int main() {
    WorldBuilder b;
    const uint32_t town = b.entity("town", 300);
    b.field(town, "people", FieldType::Int);
    b.stage("grow", "town", "void main() { FOR_EACH_TOWN(t) { town_people[t] += int(t); } }");
    const std::unique_ptr<Game> game = b.finish();
    CHECK(game->ok());

    int listed = 1;
    while (fails_cleanly(listed, VK_ERROR_OUT_OF_HOST_MEMORY, [] { VulkanContext::list_devices(); })) ++listed;
    CHECK(listed > 1);

    int tested = 0;
    const auto devices = VulkanContext::list_devices();
    const bool software = std::any_of(devices.begin(), devices.end(), [](const auto& d) { return d.usable && d.cpu(); });
    for (const auto& d : devices) {
        if (!d.usable) continue;
        ++tested;
        GameSimOptions o;
        o.device = int(d.index);
        o.spirv_cache_dir = TERNI_TEST_BINARY_DIR "/failed_start_cache";
        const auto use = [&] {
            GameSim sim(*game, o);
            sim.read_each_tick(town, "people");
            sim.tick();
            sim.field_hashes();
            sim.tick_checked();
        };
        // Every call that can fail does so once for a shortage; every seventh on a GPU next to a
        // software device, as a start takes long there and the ways out are the same. A lost
        // device, after which every call fails, takes them too.
        const int step = software && !d.cpu() ? 7 : 1;
        int n = 1, made_to_fail = 0;
        for (; fails_cleanly(n, VK_ERROR_OUT_OF_DEVICE_MEMORY, use); n += step) ++made_to_fail;
        CHECK(made_to_fail > 1);
        for (int k = 1; k < n; k += 7) made_to_fail += fails_cleanly(k, VK_ERROR_DEVICE_LOST, use);

        // tick_checked() that runs out of memory for its copies of the state works when called again
        {
            GameSim sim(*game, o);
            calls = 0, fail_at = 2, fail_with = VK_ERROR_OUT_OF_DEVICE_MEMORY, fail_only = "vkAllocateMemory";
            bool threw = false;
            try {
                sim.tick_checked();
            } catch (const std::exception&) {
                threw = true;
            }
            CHECK(threw && failed_call);
            fail_at = 0, fail_only = failed_call = nullptr;
            CHECK(sim.tick_checked().empty());
            CHECK(sim.ticks() == 1);  // the first call did none
        }

        // a buffer that is too large for the device is found before any is made
        uint64_t most = 0;
        {
            const VulkanContext ctx(d.index, false);
            most = ctx.properties().limits.maxStorageBufferRange;
        }
        const int32_t zero = 0;
        std::string error;
        buffers_made = 0;
        try {
            ComputeRunner(d.index, false, "", {{"small", &zero, 4}, {"large", nullptr, most + 4}}, {}, {}, false);
        } catch (const std::exception& e) {
            error = e.what();
        }
        CHECK(error.find("'large'") != std::string::npos);
        CHECK(buffers_made == 0);
        std::printf("failed starts on %-45s %d calls made to fail\n", d.name.c_str(), made_to_fail);
    }
    CHECK(tested > 0);
    std::printf("test_failed_start: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
