#include "wfpch.h"
#include "VulkanRendererAPI.h"
#include "VulkanContext.h"

namespace Waffle {

	void VulkanRendererAPI::Init()
	{
		WF_PROFILE_FUNCTION();
		// VulkanContext handles all initialisation - nothing to do here.
	}

	uint32_t VulkanRendererAPI::GetMaxTextureSlots() const
	{
		auto* ctx = VulkanContext::Get();
		if (!ctx || !ctx->GetPhysicalDevice())
			return 32;

		VkPhysicalDeviceProperties props{};
		vkGetPhysicalDeviceProperties(ctx->GetPhysicalDevice(), &props);
		// Vulkan guarantees at least 16 sampled images per stage.
		return props.limits.maxPerStageDescriptorSampledImages;
	}

	// The SDK renamed this structure-type token to the versioned spelling around header 340.
	#if defined(VK_HEADER_VERSION) && VK_HEADER_VERSION >= 340
		#define WF_VK_STRUCTURE_TYPE_VULKAN_12_PROPERTIES VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES
	#else
		#define WF_VK_STRUCTURE_TYPE_VULKAN_12_PROPERTIES VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_12_PROPERTIES
	#endif

	uint32_t VulkanRendererAPI::GetMaxSampleCount() const
	{
		auto* ctx = VulkanContext::Get();
		if (!ctx || !ctx->GetPhysicalDevice())
			return 1;

		// Integer attachment limits (entity picking) live in the Vulkan 1.2 property chain.
		VkPhysicalDeviceProperties2 props2{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
		VkPhysicalDeviceVulkan12Properties props12{ .sType = WF_VK_STRUCTURE_TYPE_VULKAN_12_PROPERTIES };
		props2.pNext = &props12;
		vkGetPhysicalDeviceProperties2(ctx->GetPhysicalDevice(), &props2);
		const VkPhysicalDeviceLimits& limits = props2.properties.limits;

		// Our targets mix float/UNORM color, R32_SINT picking and depth - all attachments must share one sample count,
		// so the usable count is the intersection of what each attachment class supports.
		VkSampleCountFlags supported = limits.framebufferColorSampleCounts
			& limits.framebufferDepthSampleCounts
			& limits.framebufferStencilSampleCounts
			& props12.framebufferIntegerColorSampleCounts;

		// Cap at 8 - beyond that memory cost outweighs the quality gain for our targets.
		for (uint32_t s : { 8u, 4u, 2u, 1u })
		{
			VkSampleCountFlags bit = 1u << (s == 1 ? 0 : (s == 2 ? 1 : (s == 4 ? 2 : 3)));
			if (supported & bit)
				return s;
		}
		return 1;
	}

	void VulkanRendererAPI::SetViewPort(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
	{
		auto* ctx = VulkanContext::Get();
		VkCommandBuffer cmd = ctx->GetCurrentCommandBuffer();

		// Negative height flips Vulkan's Y-down NDC to match OpenGL/GLM conventions.
		VkViewport vp{};
		vp.x        = (float)x;
		vp.y        = (float)(y + height);  // start at bottom of region
		vp.width    = (float)width;
		vp.height   = -(float)height;       // render upward
		vp.minDepth = 0.0f;
		vp.maxDepth = 1.0f;

		VkRect2D sc{};
		sc.offset = { (int32_t)x, (int32_t)y };
		sc.extent = { width, height };

		ctx->SetViewport(vp, sc);
		vkCmdSetViewport(cmd, 0, 1, &vp);
		vkCmdSetScissor(cmd, 0, 1, &sc);
	}

	void VulkanRendererAPI::SetClearColor(const glm::vec4& color)
	{
		VkClearColorValue c{};
		c.float32[0] = color.r;
		c.float32[1] = color.g;
		c.float32[2] = color.b;
		c.float32[3] = color.a;
		VulkanContext::Get()->SetClearColor(c);
	}

	void VulkanRendererAPI::Clear()
	{
		auto* ctx = VulkanContext::Get();
		if (ctx->IsRenderingActive()) return; // already rendering - skip

		// Begin swap-chain dynamic rendering with the stored clear color
		VkClearDepthStencilValue depth{ 1.0f, 0 };
		ctx->BeginSwapChainRendering(ctx->GetClearColor(), depth);

		// Apply viewport / scissor
		VkCommandBuffer cmd = ctx->GetCurrentCommandBuffer();
		VkViewport vp = ctx->GetCurrentViewport();
		VkRect2D   sc = ctx->GetCurrentScissor();
		vkCmdSetViewport(cmd, 0, 1, &vp);
		vkCmdSetScissor(cmd, 0, 1, &sc);
	}

}
