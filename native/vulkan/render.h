#pragma once

#include <cstdint>
#include <vector>
#include <vulkan/vulkan.h>

namespace lt {

struct Render;

// One renderer per single-layer SDR swapchain. The caller owns the images,
// queues, command buffers and synchronization, including retirement before
// destroyRender. The same image index must never be in flight twice.
Render* createRender(VkDevice device, PFN_vkGetDeviceProcAddr gdpa,
                     const VkPhysicalDeviceMemoryProperties& mem, VkFormat format,
                     VkExtent2D extent, const std::vector<VkImage>& images) noexcept;

// Record into an open primary command buffer on a graphics/present queue.
// The swapchain image enters and leaves in PRESENT_SRC_KHR. Wait for the
// application's render-complete semaphores at TRANSFER or ALL_COMMANDS.
bool recordRender(Render* render, VkCommandBuffer cmd, uint32_t imageIndex,
                  uint32_t flags, float seconds) noexcept;
void destroyRender(Render* render) noexcept;

} // namespace lt
