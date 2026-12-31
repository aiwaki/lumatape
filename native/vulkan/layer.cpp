// Vulkan explicit layer. Only the executable selected at launch may publish
// an output window. All graphics commands stay on the application's device.
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include "render.h"
#include "../direct_frame.h"
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
constexpr wchar_t hostKey[] = L"LumaTape.Vulkan.Host.v2";
constexpr wchar_t resultKey[] = L"LumaTape.Vulkan.Result.v2";
constexpr wchar_t targetKey[] = L"LumaTape.Vulkan.Target.v2";
constexpr wchar_t commandKey[] = L"LumaTape.Vulkan.Command.v2";
static_assert(sizeof(void*) == 8);

bool selectedExecutable() {
    // Additional processes may inherit the launch environment.
    std::vector<wchar_t> path(32768), selected(32768);
    auto n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    auto m = GetEnvironmentVariableW(L"LUMATAPE_VK_GAME", selected.data(), DWORD(selected.size()));
    return n && n < path.size() && m && m < selected.size() &&
        CompareStringOrdinal(path.data(), int(n), selected.data(), int(m), TRUE) == CSTR_EQUAL;
}
bool ownWindow(HWND w) {
    DWORD pid = 0;
    return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId();
}

// Replaced swapchains can be destroyed on another thread. Check ownership
// and update both HWND properties atomically with respect to other chains.
std::mutex signalLock;
struct Signal {
    HWND window = nullptr, controller = nullptr;
    HANDLE id = nullptr;
    ULONGLONG scanAfter = 0;
    explicit Signal(HWND w) : window(w) {
        static std::atomic<uint32_t> serial{1};
        id = HANDLE((uintptr_t(GetCurrentProcessId()) << 32) | serial.fetch_add(1));
    }
    void detach() {
        std::lock_guard guard(signalLock);
        if (GetPropW(window,hostKey) == id) {
            RemovePropW(window,resultKey);
            RemovePropW(window,hostKey);
        }
    }
    ~Signal() { detach(); }
    bool attach() {
        std::lock_guard guard(signalLock);
        if (!ownWindow(window)) return false;
        if (GetPropW(window,hostKey) == id) return true;
        if (!SetPropW(window,hostKey,id)) return false;
        RemovePropW(window,resultKey);
        return true;
    }
    DWORD command() {
        if (GetForegroundWindow()!=window || IsIconic(window)) return 0;
        const auto now = GetTickCount64();
        if (now >= scanAfter) {
            scanAfter = now+250;
            controller = FindWindowW(L"LumaTape.Control",nullptr);
        }
        if (!controller) return 0;
        auto before = uintptr_t(GetPropW(controller,commandKey));
        if (!before || GetPropW(controller,targetKey)!=window) return 0;
        auto after = uintptr_t(GetPropW(controller,commandKey));
        if (!lt::liveCommand(before, after, DWORD(GetTickCount64()))) return 0;
        return DWORD(after);
    }
    void acknowledge(DWORD ticket) {
        std::lock_guard guard(signalLock);
        if (GetPropW(window,hostKey)!=id) return;
        if (ticket && command()==ticket) {
            SetPropW(window,resultKey,HANDLE((GetTickCount64()<<32) | (ticket & lt::generationMask) | 5u));
        } else if (GetPropW(window,resultKey)) RemovePropW(window,resultKey);
    }
};

// Dispatchable Vulkan objects share the loader's first dispatch pointer with
// their parent. Never hold the registry lock across any downstream Vulkan call.
template<class T> void* key(T object) {
    void* table = nullptr;
    if (object) std::memcpy(&table,object,sizeof table);
    return table;
}
template<class T> struct Registry {
    std::mutex lock;
    std::unordered_map<void*,std::shared_ptr<T>> objects;
    template<class H> std::shared_ptr<T> get(H handle, bool remove=false) {
        std::lock_guard guard(lock);
        auto it = objects.find(key(handle));
        if (it==objects.end()) return {};
        auto obj = it->second;
        if (remove) objects.erase(it);
        return obj;
    }
    template<class H> void put(H handle, const std::shared_ptr<T>& obj) {
        std::lock_guard guard(lock);
        objects.emplace(key(handle),obj);
    }
};
template<class T> T* findInfo(const void* node, VkStructureType type, VkLayerFunction fn) {
    for (auto p = static_cast<const VkBaseInStructure*>(node); p; p=p->pNext) {
        if (p->sType==type && reinterpret_cast<const T*>(p)->function==fn)
            return const_cast<T*>(reinterpret_cast<const T*>(p));
    }
    return nullptr;
}

struct Instance {
    VkInstance handle{};
    PFN_vkGetInstanceProcAddr next{};
    PFN_GetPhysicalDeviceProcAddr physicalProc{};
    bool enabled{};
    std::mutex lock;
    std::unordered_map<VkSurfaceKHR,HWND> windows;
    PFN_vkDestroyInstance destroy{};
    PFN_vkCreateWin32SurfaceKHR createSurface{};
    PFN_vkDestroySurfaceKHR destroySurface{};
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR caps{};
    PFN_vkGetPhysicalDeviceFormatProperties format{};
    PFN_vkGetPhysicalDeviceQueueFamilyProperties families{};
    PFN_vkGetPhysicalDeviceMemoryProperties memory{};
};
Registry<Instance> instances;

#define DEVICE_CALLS(X) \
 X(DestroyDevice) X(GetDeviceQueue) X(GetDeviceQueue2) X(CreateSwapchainKHR) \
 X(DestroySwapchainKHR) X(QueuePresentKHR) X(GetSwapchainImagesKHR) \
 X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) \
 X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) \
 X(CreateSemaphore) X(DestroySemaphore) X(QueueSubmit) X(ResetCommandBuffer) \
 X(BeginCommandBuffer) X(EndCommandBuffer)

struct Swap;
struct Device {
    std::shared_ptr<Instance> owner;
    VkPhysicalDevice physical{};
    VkDevice handle{};
    PFN_vkGetDeviceProcAddr next{};
    PFN_vkSetDeviceLoaderData setData{};
    VkPhysicalDeviceMemoryProperties memory{};
    std::vector<VkQueueFamilyProperties> families;
    std::mutex lock;
    std::unordered_map<VkQueue,uint32_t> queues;
    std::unordered_map<VkSwapchainKHR,std::shared_ptr<Swap>> swaps;
#define PROC(name) PFN_vk##name name{};
    DEVICE_CALLS(PROC)
#undef PROC
    void track(VkQueue q, uint32_t family) noexcept {
        if (q && family<families.size() && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
            try {
                std::lock_guard guard(lock);
                queues.emplace(q,family);
            } catch (...) {} // Tracking is optional.
        }
    }
};
Registry<Device> devices;

struct Slot {
    VkSemaphore ready{};
    VkFence fence{};
    VkCommandBuffer cmd{};
    bool pending = false;
    std::vector<VkPipelineStageFlags> stages;
};
struct Swap {
    Device& d;
    VkSwapchainKHR handle;
    Signal signal;
    VkFormat format;
    VkExtent2D extent;
    std::mutex lock;
    VkCommandPool pool{};
    uint32_t family = UINT32_MAX;
    std::vector<Slot> slots;
    lt::Render* render = nullptr;
    bool retired = false;

    Swap(Device& dev, VkSwapchainKHR chain, HWND hwnd, const VkSwapchainCreateInfoKHR& ci)
        : d(dev), handle(chain), signal(hwnd), format(ci.imageFormat), extent(ci.imageExtent) {}
    ~Swap() {
        signal.detach();
        // Wait on our own successful submissions, never idle unrelated queues.
        for (auto& s : slots) {
            if (s.pending) d.WaitForFences(d.handle,1,&s.fence,VK_TRUE,UINT64_MAX);
            if (s.fence) d.DestroyFence(d.handle,s.fence,nullptr);
            if (s.ready) d.DestroySemaphore(d.handle,s.ready,nullptr);
        }
        if (pool) d.DestroyCommandPool(d.handle,pool,nullptr);
        lt::destroyRender(render);
    }
    bool prepare(uint32_t queueFamily) {
        uint32_t count = 0;
        if (d.GetSwapchainImagesKHR(d.handle,handle,&count,nullptr)!=VK_SUCCESS || !count) return false;
        std::vector<VkImage> images(count);
        if (d.GetSwapchainImagesKHR(d.handle,handle,&count,images.data())!=VK_SUCCESS) return false;
        VkCommandPoolCreateInfo pc{};
        pc.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pc.queueFamilyIndex = queueFamily;
        VkCommandPool result{};
        if (d.CreateCommandPool(d.handle,&pc,nullptr,&result)!=VK_SUCCESS) return false;
        pool = result;
        VkCommandBufferAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc.commandPool = pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VkSemaphoreCreateInfo sem{};
        sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkFenceCreateInfo fence{};
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        // Present waits belong to swapchain images. A frame-in-flight index
        // does not prove the presentation engine has consumed a semaphore.
        slots.resize(count);
        for (auto& s : slots) {
            VkSemaphore ready{};
            VkFence complete{};
            if (d.AllocateCommandBuffers(d.handle,&alloc,&s.cmd)!=VK_SUCCESS ||
                d.setData(d.handle,s.cmd)!=VK_SUCCESS ||
                d.CreateSemaphore(d.handle,&sem,nullptr,&ready)!=VK_SUCCESS) return false;
            s.ready = ready;
            if (d.CreateFence(d.handle,&fence,nullptr,&complete)!=VK_SUCCESS) return false;
            s.fence = complete;
        }
        family = queueFamily;
        render = lt::createRender(d.handle,d.next,d.memory,format,extent,images);
        return render!=nullptr;
    }
    VkSemaphore submit(VkQueue queue, uint32_t qf, uint32_t index, const VkPresentInfoKHR& in, DWORD ticket) {
        if (!render && !prepare(qf)) return {};
        if (family!=qf || index>=slots.size()) return {};
        auto& s = slots[index];
        if (s.pending && d.WaitForFences(d.handle,1,&s.fence,VK_TRUE,100000000)!=VK_SUCCESS) return {};
        s.pending = false;
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (d.ResetCommandBuffer(s.cmd,0)!=VK_SUCCESS ||
            d.BeginCommandBuffer(s.cmd,&begin)!=VK_SUCCESS ||
            !lt::recordRender(render,s.cmd,index,ticket & lt::commandMask,float(GetTickCount64()%3600000)/1000.f) ||
            d.EndCommandBuffer(s.cmd)!=VK_SUCCESS) return {};
        s.stages.assign(in.waitSemaphoreCount,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = in.waitSemaphoreCount;
        submit.pWaitSemaphores = in.pWaitSemaphores;
        submit.pWaitDstStageMask = s.stages.data();
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &s.cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &s.ready;
        if (d.ResetFences(d.handle,1,&s.fence)!=VK_SUCCESS || signal.command()!=ticket ||
            d.QueueSubmit(queue,1,&submit,s.fence)!=VK_SUCCESS) return {};
        s.pending = true;
        return s.ready;
    }
    void retire() {
        retired = true;
        signal.detach();
    }
};

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* alloc, VkInstance* out) {
    auto info = findInfo<VkLayerInstanceCreateInfo>(ci->pNext,VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO,VK_LAYER_LINK_INFO);
    if (!info || !info->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    auto link = info->u.pLayerInfo;
    auto next = link->pfnNextGetInstanceProcAddr;
    auto phys = link->pfnNextGetPhysicalDeviceProcAddr;
    info->u.pLayerInfo = link->pNext;
    auto create = reinterpret_cast<PFN_vkCreateInstance>(next(nullptr,"vkCreateInstance"));
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;
    auto res = create(ci,alloc,out);
    if (res!=VK_SUCCESS) return res;
#define INSTANCE(name) reinterpret_cast<PFN_vk##name>(next(*out,"vk" #name))
    auto destroy = INSTANCE(DestroyInstance);
    try {
        auto i = std::make_shared<Instance>();
        i->handle = *out;
        i->next = next;
        i->physicalProc = phys;
        i->enabled = selectedExecutable();
        i->destroy = destroy;
        i->createSurface = INSTANCE(CreateWin32SurfaceKHR);
        i->destroySurface = INSTANCE(DestroySurfaceKHR);
        i->caps = INSTANCE(GetPhysicalDeviceSurfaceCapabilitiesKHR);
        i->format = INSTANCE(GetPhysicalDeviceFormatProperties);
        i->families = INSTANCE(GetPhysicalDeviceQueueFamilyProperties);
        i->memory = INSTANCE(GetPhysicalDeviceMemoryProperties);
        instances.put(*out,i);
    } catch (...) {
        destroy(*out,alloc);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
#undef INSTANCE
    return res;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance h, const VkAllocationCallbacks* a) {
    if (auto i = instances.get(h,true)) i->destroy(h,a);
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateWin32SurfaceKHR(VkInstance h, const VkWin32SurfaceCreateInfoKHR* ci,
                                                       const VkAllocationCallbacks* a, VkSurfaceKHR* out) {
    auto i = instances.get(h);
    if (!i || !i->createSurface) return VK_ERROR_EXTENSION_NOT_PRESENT;
    auto result = i->createSurface(h,ci,a,out);
    if (result==VK_SUCCESS && i->enabled && ownWindow(ci->hwnd)) {
        try {
            std::lock_guard guard(i->lock);
            i->windows[*out] = ci->hwnd;
        } catch (...) {}
    }
    return result;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySurfaceKHR(VkInstance h, VkSurfaceKHR surface, const VkAllocationCallbacks* a) {
    auto i = instances.get(h);
    if (!i) return;
    {
        std::lock_guard guard(i->lock);
        i->windows.erase(surface);
    }
    i->destroySurface(h,surface,a);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* ci,
                                               const VkAllocationCallbacks* alloc, VkDevice* out) {
    auto owner = instances.get(physical);
    auto info = findInfo<VkLayerDeviceCreateInfo>(ci->pNext,VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO,VK_LAYER_LINK_INFO);
    auto data = findInfo<VkLayerDeviceCreateInfo>(ci->pNext,VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO,VK_LOADER_DATA_CALLBACK);
    if (!owner || !info || !info->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    auto link = info->u.pLayerInfo;
    auto next = link->pfnNextGetDeviceProcAddr;
    auto create = reinterpret_cast<PFN_vkCreateDevice>(link->pfnNextGetInstanceProcAddr(owner->handle,"vkCreateDevice"));
    info->u.pLayerInfo = link->pNext;
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;
    auto res = create(physical,ci,alloc,out);
    if (res!=VK_SUCCESS) return res;
    try {
        auto d = std::make_shared<Device>();
        d->owner = owner;
        d->physical = physical;
        d->handle = *out;
        d->next = next;
#define LOAD(name) d->name = reinterpret_cast<PFN_vk##name>(next(*out,"vk" #name));
        DEVICE_CALLS(LOAD)
#undef LOAD
        if (owner->enabled && data && owner->caps) {
            d->setData = data->u.pfnSetDeviceLoaderData;
            owner->memory(physical,&d->memory);
            uint32_t count = 0;
            owner->families(physical,&count,nullptr);
            d->families.resize(count);
            owner->families(physical,&count,d->families.data());
        }
        devices.put(*out,d);
    } catch (...) {
        reinterpret_cast<PFN_vkDestroyDevice>(next(*out,"vkDestroyDevice"))(*out,alloc);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return res;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice h, const VkAllocationCallbacks* a) {
    if (auto d = devices.get(h,true)) {
        d->swaps.clear();
        d->DestroyDevice(h,a);
    }
}
VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice h, uint32_t family, uint32_t index, VkQueue* out) {
    if (auto d = devices.get(h)) {
        d->GetDeviceQueue(h,family,index,out);
        d->track(*out,family);
    }
}
VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue2(VkDevice h, const VkDeviceQueueInfo2* ci, VkQueue* out) {
    if (auto d = devices.get(h)) {
        d->GetDeviceQueue2(h,ci,out);
        if (!ci->flags) d->track(*out,ci->queueFamilyIndex);
    }
}

constexpr VkImageUsageFlags requiredUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
HWND compatible(Device& d, const VkSwapchainCreateInfoKHR& ci) {
    if (!d.setData || !d.GetSwapchainImagesKHR || ci.imageArrayLayers!=1 ||
        ci.imageColorSpace!=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ||
        ci.preTransform!=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ||
        (ci.flags & (VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR | VK_SWAPCHAIN_CREATE_SPLIT_INSTANCE_BIND_REGIONS_BIT_KHR |
                     VK_SWAPCHAIN_CREATE_DEFERRED_MEMORY_ALLOCATION_BIT_KHR)) ||
        ci.presentMode==VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR ||
        ci.presentMode==VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR) return nullptr;
    if (ci.imageFormat!=VK_FORMAT_R8G8B8A8_UNORM && ci.imageFormat!=VK_FORMAT_B8G8R8A8_UNORM &&
        ci.imageFormat!=VK_FORMAT_R8G8B8A8_SRGB && ci.imageFormat!=VK_FORMAT_B8G8R8A8_SRGB) return nullptr;
    for (auto p = static_cast<const VkBaseInStructure*>(ci.pNext); p; p=p->pNext) {
        if (p->sType==VK_STRUCTURE_TYPE_DEVICE_GROUP_SWAPCHAIN_CREATE_INFO_KHR) return nullptr;
    }
    HWND hwnd;
    {
        std::lock_guard guard(d.owner->lock);
        auto it = d.owner->windows.find(ci.surface);
        if (it==d.owner->windows.end()) return nullptr;
        hwnd = it->second;
    }
    if (!ownWindow(hwnd)) return nullptr;
    VkSurfaceCapabilitiesKHR caps{};
    if (d.owner->caps(d.physical,ci.surface,&caps)!=VK_SUCCESS ||
        (caps.supportedUsageFlags & requiredUsage)!=requiredUsage) return nullptr;
    VkFormatProperties format{};
    d.owner->format(d.physical,ci.imageFormat,&format);
    constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
    return (format.optimalTilingFeatures & needed)==needed ? hwnd : nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice h, const VkSwapchainCreateInfoKHR* ci,
                                                    const VkAllocationCallbacks* a, VkSwapchainKHR* out) {
    auto d = devices.get(h);
    if (!d || !d->CreateSwapchainKHR) return VK_ERROR_EXTENSION_NOT_PRESENT;
    HWND hwnd = compatible(*d,*ci);
    auto adjusted = *ci;
    if (hwnd) adjusted.imageUsage |= requiredUsage;
    // Creation retires oldSwapchain even on failure. Never retry this call.
    if (ci->oldSwapchain) {
        std::shared_ptr<Swap> old;
        {
            std::lock_guard guard(d->lock);
            auto it = d->swaps.find(ci->oldSwapchain);
            if (it!=d->swaps.end()) old = it->second;
        }
        if (old) {
            std::lock_guard guard(old->lock);
            old->retire();
        }
    }
    auto result = d->CreateSwapchainKHR(h,hwnd ? &adjusted : ci,a,out);
    if (result==VK_SUCCESS && hwnd) {
        try {
            auto swap = std::make_shared<Swap>(*d,*out,hwnd,*ci);
            std::lock_guard guard(d->lock);
            d->swaps.emplace(*out,swap);
        } catch (...) {} // The game's swapchain remains usable without the effect.
    }
    return result;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR(VkDevice h, VkSwapchainKHR chain, const VkAllocationCallbacks* a) {
    auto d = devices.get(h);
    if (!d) return;
    std::shared_ptr<Swap> retired;
    {
        std::lock_guard guard(d->lock);
        auto it = d->swaps.find(chain);
        if (it!=d->swaps.end()) {
            retired = std::move(it->second);
            d->swaps.erase(it);
        }
    }
    retired.reset();
    d->DestroySwapchainKHR(h,chain,a);
}

bool supportedPresent(const VkPresentInfoKHR& in) {
    for (auto p = static_cast<const VkBaseInStructure*>(in.pNext); p; p=p->pNext) {
        if (p->sType==VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR ||
            p->sType==VK_STRUCTURE_TYPE_DEVICE_GROUP_PRESENT_INFO_KHR) return false;
    }
    return true;
}
bool shown(VkResult result) { return result==VK_SUCCESS || result==VK_SUBOPTIMAL_KHR; }
VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* in) {
    auto d = devices.get(queue);
    if (!d || !d->QueuePresentKHR) return VK_ERROR_EXTENSION_NOT_PRESENT;
    uint32_t family = UINT32_MAX;
    std::shared_ptr<Swap> swap;
    if (in->swapchainCount>1) {
        // A shared set of waits cannot be split. A chain switching between
        // single and grouped presents must not leave the game marked active.
        for (uint32_t j=0; j<in->swapchainCount; ++j) {
            std::shared_ptr<Swap> current;
            {
                std::lock_guard guard(d->lock);
                auto it = d->swaps.find(in->pSwapchains[j]);
                if (it!=d->swaps.end()) current = it->second;
            }
            if (current) {
                std::lock_guard guard(current->lock);
                current->retire();
            }
        }
    }
    if (in->swapchainCount==1) {
        std::lock_guard guard(d->lock);
        auto q = d->queues.find(queue);
        if (q!=d->queues.end()) family = q->second;
        auto it = d->swaps.find(in->pSwapchains[0]);
        if (it!=d->swaps.end()) swap = it->second;
    }
    if (!swap) return d->QueuePresentKHR(queue,in);
    std::unique_lock guard(swap->lock);
    if (swap->retired || family==UINT32_MAX || !supportedPresent(*in) || !swap->signal.attach()) {
        swap->retire();
        guard.unlock();
        return d->QueuePresentKHR(queue,in);
    }
    DWORD ticket = swap->signal.command();
    VkSemaphore ready{};
    if (ticket) {
        try { ready = swap->submit(queue,family,in->pImageIndices[0],*in,ticket); }
        catch (...) { ready = {}; }
        if (!ready && (!swap->render || ticket==swap->signal.command())) swap->retire();
    }
    auto present = *in;
    if (ready) {
        // After QueueSubmit consumes the application's waits, forward exactly
        // once, waiting on our semaphore even if the command has since expired.
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &ready;
    }
    auto result = d->QueuePresentKHR(queue,&present);
    // OOM on Present normally permits a retry with identical waits. Once
    // consumed by the GPU those waits cannot be restored. Per the Vulkan
    // presentation contract, report device loss instead of hanging a retry.
    if (ready && (result==VK_ERROR_OUT_OF_HOST_MEMORY || result==VK_ERROR_OUT_OF_DEVICE_MEMORY)) {
        result = VK_ERROR_DEVICE_LOST;
        if (present.pResults) *present.pResults = result;
    }
    if (!shown(result) || (present.pResults && !shown(*present.pResults))) swap->retire();
    else if (!swap->retired) swap->signal.acknowledge(ready ? ticket : 0);
    return result;
}

#define ENTRY(name) if (std::strcmp(proc,#name)==0) return reinterpret_cast<PFN_vkVoidFunction>(name)
PFN_vkVoidFunction deviceEntry(const char* proc, PFN_vkVoidFunction next) {
    if (!next) return nullptr;
    ENTRY(vkDestroyDevice);
    ENTRY(vkGetDeviceQueue);
    ENTRY(vkGetDeviceQueue2);
    ENTRY(vkCreateSwapchainKHR);
    ENTRY(vkDestroySwapchainKHR);
    ENTRY(vkQueuePresentKHR);
    return next;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice h, const char* proc) {
    ENTRY(vkGetDeviceProcAddr);
    auto d = devices.get(h);
    return d ? deviceEntry(proc,d->next(h,proc)) : nullptr;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance h, const char* proc) {
    ENTRY(vkGetInstanceProcAddr);
    ENTRY(vkCreateInstance);
    if (!h) return nullptr;
    ENTRY(vkGetDeviceProcAddr);
    ENTRY(vkCreateDevice);
    ENTRY(vkDestroyInstance);
    auto i = instances.get(h);
    if (!i) return nullptr;
    auto next = i->next(h,proc);
    if (!next) return nullptr;
    ENTRY(vkCreateWin32SurfaceKHR);
    ENTRY(vkDestroySurfaceKHR);
    return deviceEntry(proc,next);
}
#undef ENTRY
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL physicalEntry(VkInstance h, const char* proc) {
    auto i = instances.get(h);
    return i && i->physicalProc ? i->physicalProc(h,proc) : nullptr;
}
} // namespace

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* p) {
    if (!p || p->sType!=LAYER_NEGOTIATE_INTERFACE_STRUCT || p->loaderLayerInterfaceVersion<2)
        return VK_ERROR_INITIALIZATION_FAILED;
    p->loaderLayerInterfaceVersion = 2;
    p->pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
    p->pfnGetDeviceProcAddr = vkGetDeviceProcAddr;
    p->pfnGetPhysicalDeviceProcAddr = physicalEntry;
    return VK_SUCCESS;
}
