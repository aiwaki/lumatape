#include "render.h"
#include "../direct_frame.h"
#include "shaders/embedded.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace lt {
namespace {

constexpr VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

template<class T>
T info(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

VkImageMemoryBarrier transition(VkImage image, VkImageLayout before, VkImageLayout after,
                                VkAccessFlags src, VkAccessFlags dst) {
    auto b = info<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = before;
    b.newLayout = after;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = colorRange;
    return b;
}

} // namespace

// Dispatch to the next layer on this device. No global loader state.
#define LT_RENDER_FUNCTIONS(X) \
    X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) \
    X(CreateImage) X(DestroyImage) X(CreateImageView) X(DestroyImageView) \
    X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) \
    X(CreateSampler) X(DestroySampler) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) \
    X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
    X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateGraphicsPipelines) X(DestroyPipeline) \
    X(CreateShaderModule) X(DestroyShaderModule) X(CmdPipelineBarrier) X(CmdCopyImage) \
    X(CmdBeginRenderPass) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) \
    X(CmdDraw) X(CmdEndRenderPass)

struct Render {
    struct Slot {
        VkImage target{};  // borrowed from the swapchain
        VkImage copy{};
        VkDeviceMemory memory{};
        VkImageView targetView{}, copyView{};
        VkFramebuffer framebuffer{};
        VkDescriptorSet set{};
    };

    VkDevice device{};
    VkFormat format{};
    VkExtent2D extent{};
    VkRenderPass pass{};
    VkDescriptorSetLayout setLayout{};
    VkDescriptorPool pool{};
    VkSampler sampler{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    std::vector<Slot> slots;

#define LT_DECLARE(name) PFN_vk##name name{};
    LT_RENDER_FUNCTIONS(LT_DECLARE)
#undef LT_DECLARE

    bool load(PFN_vkGetDeviceProcAddr gdpa) {
#define LT_LOAD(name)                                     \
        {                                                 \
            const auto fn = gdpa(device, "vk" #name);     \
            if (!fn) return false;                        \
            static_assert(sizeof(fn) == sizeof(name));    \
            std::memcpy(&name, &fn, sizeof(fn));          \
        }
        LT_RENDER_FUNCTIONS(LT_LOAD)
#undef LT_LOAD
#undef LT_RENDER_FUNCTIONS
        return true;
    }

    // Only adopt successful outputs. A failed Vulkan call may overwrite
    // its output with an undefined value.
    template<class F, class T, class H>
    bool create(F fn, const T& desc, H& out) const {
        H candidate{};
        if (fn(device, &desc, nullptr, &candidate) != VK_SUCCESS) return false;
        out = candidate;
        return true;
    }

    ~Render() {
        if (pool) DestroyDescriptorPool(device, pool, nullptr);
        for (const auto& s : slots) {
            if (s.framebuffer) DestroyFramebuffer(device, s.framebuffer, nullptr);
            if (s.targetView) DestroyImageView(device, s.targetView, nullptr);
            if (s.copyView) DestroyImageView(device, s.copyView, nullptr);
            if (s.copy) DestroyImage(device, s.copy, nullptr);
            if (s.memory) FreeMemory(device, s.memory, nullptr);
        }
        if (pipeline) DestroyPipeline(device, pipeline, nullptr);
        if (layout) DestroyPipelineLayout(device, layout, nullptr);
        if (setLayout) DestroyDescriptorSetLayout(device, setLayout, nullptr);
        if (sampler) DestroySampler(device, sampler, nullptr);
        if (pass) DestroyRenderPass(device, pass, nullptr);
    }

    bool createPass() {
        VkAttachmentDescription color{};
        color.format = format;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        const VkAttachmentReference output{0, color.initialLayout};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &output;
        auto rp = info<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
        rp.attachmentCount = 1;
        rp.pAttachments = &color;
        rp.subpassCount = 1;
        rp.pSubpasses = &subpass;
        return create(CreateRenderPass, rp, pass);
    }

    bool createBindings(uint32_t count) {
        auto sm = info<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
        sm.minFilter = sm.magFilter = VK_FILTER_LINEAR;
        sm.addressModeU = sm.addressModeV = sm.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (!create(CreateSampler, sm, sampler)) return false;

        const VkDescriptorSetLayoutBinding bindings[] = {
            {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}
        };
        auto sl = info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        sl.bindingCount = 2;
        sl.pBindings = bindings;
        if (!create(CreateDescriptorSetLayout, sl, setLayout)) return false;

        const VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, count}, {VK_DESCRIPTOR_TYPE_SAMPLER, count}
        };
        auto dp = info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        dp.maxSets = count;
        dp.poolSizeCount = 2;
        dp.pPoolSizes = sizes;
        if (!create(CreateDescriptorPool, dp, pool)) return false;

        const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Frame)};
        auto pl = info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pl.setLayoutCount = 1;
        pl.pSetLayouts = &setLayout;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &range;
        return create(CreatePipelineLayout, pl, layout);
    }

    template<size_t N>
    bool shader(const uint32_t (&words)[N], VkShaderModule& module) const {
        auto sm = info<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        sm.codeSize = sizeof(words);
        sm.pCode = words;
        return create(CreateShaderModule, sm, module);
    }

    bool createPipeline(bool srgb) {
        VkShaderModule vs{}, fs{};
        if (!shader(ltvk::vert, vs)) return false;
        const bool ok = srgb ? shader(ltvk::fragSrgb, fs) : shader(ltvk::fragUnorm, fs);
        const bool built = ok && buildPipeline(vs, fs);
        if (fs) DestroyShaderModule(device, fs, nullptr);
        DestroyShaderModule(device, vs, nullptr);
        return built;
    }

    bool buildPipeline(VkShaderModule vs, VkShaderModule fs) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].pName = stages[1].pName = "main";
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vs;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fs;

        auto vert = info<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
        auto ia = info<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
        const VkRect2D rect{{0, 0}, extent};
        auto vp = info<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
        vp.viewportCount = vp.scissorCount = 1;
        vp.pViewports = &viewport;
        vp.pScissors = &rect;
        auto rs = info<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.lineWidth = 1.0f;
        auto ms = info<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        auto cb = info<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
        VkPipelineColorBlendAttachmentState color{};
        color.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        cb.attachmentCount = 1;
        cb.pAttachments = &color;
        auto gp = info<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vert;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pColorBlendState = &cb;
        gp.layout = layout;
        gp.renderPass = pass;
        VkPipeline result{};
        if (CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, nullptr, &result) != VK_SUCCESS)
            return false;
        pipeline = result;
        return true;
    }

    bool createSlot(Slot& s, const VkPhysicalDeviceMemoryProperties& mem) const {
        auto img = info<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
        img.imageType = VK_IMAGE_TYPE_2D;
        img.format = format;
        img.extent = {extent.width, extent.height, 1};
        img.mipLevels = img.arrayLayers = 1;
        img.samples = VK_SAMPLE_COUNT_1_BIT;
        img.tiling = VK_IMAGE_TILING_OPTIMAL;
        img.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        img.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (!create(CreateImage, img, s.copy)) return false;

        VkMemoryRequirements req{};
        GetImageMemoryRequirements(device, s.copy, &req);
        auto alloc = info<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        alloc.allocationSize = req.size;
        // The application owns the device feature list. Never assume that
        // optional coherent VRAM was enabled on AMD devices.
        constexpr VkMemoryPropertyFlags excluded = VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT |
            VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD;
        for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
            const auto properties = mem.memoryTypes[i].propertyFlags;
            if (!(req.memoryTypeBits & (1u << i)) || !(properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
                (properties & excluded))
                continue;
            alloc.memoryTypeIndex = i;
            VkDeviceMemory memory{};
            const auto result = AllocateMemory(device, &alloc, nullptr, &memory);
            if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY) continue;
            if (result != VK_SUCCESS) return false;
            s.memory = memory;
            break;
        }
        if (!s.memory || BindImageMemory(device, s.copy, s.memory, 0) != VK_SUCCESS) return false;

        auto view = info<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = colorRange;
        view.image = s.copy;
        if (!create(CreateImageView, view, s.copyView)) return false;
        view.image = s.target;
        if (!create(CreateImageView, view, s.targetView)) return false;
        auto fb = info<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
        fb.renderPass = pass;
        fb.attachmentCount = 1;
        fb.pAttachments = &s.targetView;
        fb.width = extent.width;
        fb.height = extent.height;
        fb.layers = 1;
        if (!create(CreateFramebuffer, fb, s.framebuffer)) return false;

        auto set = info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        set.descriptorPool = pool;
        set.descriptorSetCount = 1;
        set.pSetLayouts = &setLayout;
        if (AllocateDescriptorSets(device, &set, &s.set) != VK_SUCCESS) return false;
        const VkDescriptorImageInfo sampled{VK_NULL_HANDLE, s.copyView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkDescriptorImageInfo filter{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = writes[1].dstSet = s.set;
        writes[0].descriptorCount = writes[1].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        writes[0].pImageInfo = &sampled;
        writes[1].dstBinding = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        writes[1].pImageInfo = &filter;
        UpdateDescriptorSets(device, 2, writes, 0, nullptr);
        return true;
    }
};

Render* createRender(VkDevice device, PFN_vkGetDeviceProcAddr gdpa,
                     const VkPhysicalDeviceMemoryProperties& mem, VkFormat format,
                     VkExtent2D extent, const std::vector<VkImage>& images) noexcept {
    const bool srgb = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB;
    if (!srgb && format != VK_FORMAT_B8G8R8A8_UNORM && format != VK_FORMAT_R8G8B8A8_UNORM)
        return nullptr;
    if (!device || !gdpa || !extent.width || !extent.height || images.empty() ||
        images.size() > UINT32_MAX || mem.memoryTypeCount > VK_MAX_MEMORY_TYPES ||
        std::find(images.begin(), images.end(), VK_NULL_HANDLE) != images.end())
        return nullptr;
    try {
        auto r = std::make_unique<Render>();
        r->device = device;
        r->format = format;
        r->extent = extent;
        if (!r->load(gdpa) || !r->createPass() ||
            !r->createBindings(static_cast<uint32_t>(images.size())) || !r->createPipeline(srgb))
            return nullptr;

        r->slots.resize(images.size());
        for (size_t i = 0; i < images.size(); ++i) {
            r->slots[i].target = images[i];
            if (!r->createSlot(r->slots[i], mem)) return nullptr;
        }
        return r.release();
    } catch (...) {
        return nullptr;
    }
}

void destroyRender(Render* render) noexcept {
    delete render;
}

bool recordRender(Render* r, VkCommandBuffer cmd, uint32_t imageIndex,
                  uint32_t flags, float seconds) noexcept {
    if (!r || !cmd || imageIndex >= r->slots.size() || !validFlags(flags) ||
        !std::isfinite(seconds) || seconds < 0)
        return false;

    const auto& s = r->slots[imageIndex];
    // The full copy overwrites the scratch image on every use. Discard its
    // previous contents even if the previous recording was never submitted.
    const VkImageMemoryBarrier beforeCopy[] = {
        transition(s.target, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        transition(s.copy, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   0, VK_ACCESS_TRANSFER_WRITE_BIT)
    };
    r->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 0, nullptr, 0, nullptr, 2, beforeCopy);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {r->extent.width, r->extent.height, 1};
    r->CmdCopyImage(cmd, s.target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    s.copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    const VkImageMemoryBarrier beforeDraw[] = {
        transition(s.target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
        transition(s.copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)
    };
    r->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          0, 0, nullptr, 0, nullptr, 2, beforeDraw);
    auto begin = info<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    begin.renderPass = r->pass;
    begin.framebuffer = s.framebuffer;
    begin.renderArea.extent = r->extent;
    r->CmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    r->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->pipeline);
    r->CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->layout, 0, 1, &s.set, 0, nullptr);
    const Frame frame = makeFrame(r->extent.width, r->extent.height, flags, seconds);
    r->CmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(frame), &frame);
    r->CmdDraw(cmd, 3, 1, 0, 0);
    r->CmdEndRenderPass(cmd);

    const auto present = transition(s.target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0);
    r->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                          0, 0, nullptr, 0, nullptr, 1, &present);
    return true;
}

} // namespace lt
