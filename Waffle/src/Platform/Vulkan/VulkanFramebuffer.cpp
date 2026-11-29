#include "wfpch.h"
#include "VulkanFramebuffer.h"
#include "VulkanContext.h"
#include "VulkanUtils.h"

#include "Waffle/Renderer/RenderCommand.h"

#include "backends/imgui_impl_vulkan.h"

namespace Waffle {

	static bool IsDepthFormat(FramebufferTextureFormat fmt)
	{
		return fmt == FramebufferTextureFormat::DEPTH24STENCIL8;
	}

	static VkFormat WaffleFormatToVulkan(FramebufferTextureFormat fmt)
	{
		switch (fmt)
		{
		case FramebufferTextureFormat::RGBA8:            return VK_FORMAT_R8G8B8A8_UNORM;
		case FramebufferTextureFormat::RGBA16F:          return VK_FORMAT_R16G16B16A16_SFLOAT;
		case FramebufferTextureFormat::RED_INTEGER:      return VK_FORMAT_R32_SINT;
		case FramebufferTextureFormat::DEPTH24STENCIL8:  return VK_FORMAT_D24_UNORM_S8_UINT;
		default: WF_CORE_ASSERT(false); return VK_FORMAT_UNDEFINED;
		}
	}

	static bool IsIntegerFormat(VkFormat fmt)
	{
		return fmt == VK_FORMAT_R32_SINT;
	}

	VulkanFramebuffer::VulkanFramebuffer(const FramebufferSpecification& spec)
		: m_Specification(spec)
	{
		for (auto& att : spec.Attachments.Attachments)
		{
			if (IsDepthFormat(att.TextureFormat))
				m_DepthAttachmentSpec = att;
			else
				m_ColorAttachmentSpecs.push_back(att);
		}
		Invalidate();
	}

	VulkanFramebuffer::~VulkanFramebuffer()
	{
		CleanupAttachments();

		auto* ctx = VulkanContext::Get();
		if (m_PixelStaging != VK_NULL_HANDLE && ctx)
			vmaDestroyBuffer(ctx->GetVmaAllocator(), m_PixelStaging, m_PixelStagingAllocation);
		m_PixelStaging = VK_NULL_HANDLE;
	}

	void VulkanFramebuffer::Invalidate()
	{
		CleanupAttachments();

		// Clamp to what the device supports for our attachment mix (color + integer picking + depth).
		uint32_t requested = RenderCommand::ClampSampleCount(m_Specification.Samples);
		if (requested != m_Specification.Samples)
		{
			WF_CORE_WARN("Framebuffer sample count {0} unsupported by device - clamping to {1}", m_Specification.Samples, requested);
			m_Specification.Samples = requested;
		}
		m_SampleCount = (VkSampleCountFlagBits)m_Specification.Samples;
		bool multisampled = IsMultisampled();

		auto* ctx = VulkanContext::Get();
		VkDevice dev = ctx->GetDevice();
		uint32_t w = m_Specification.Width;
		uint32_t h = m_Specification.Height;

		size_t numColor = m_ColorAttachmentSpecs.size();
		m_ColorImages.resize(numColor);
		m_ColorAllocations.resize(numColor);
		m_ColorImageViews.resize(numColor);
		m_ColorSamplers.resize(numColor, VK_NULL_HANDLE);
		m_ColorImGuiDescriptorSets.resize(numColor, VK_NULL_HANDLE);
		m_ColorFormats.resize(numColor);

		// Track actual layout so Bind() never transitions from the wrong source layout.
		m_ColorCurrentLayouts.resize(numColor, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

		if (multisampled)
		{
			m_ResolveImages.resize(numColor);
			m_ResolveAllocations.resize(numColor);
			m_ResolveImageViews.resize(numColor);
			m_ResolveSamplers.resize(numColor, VK_NULL_HANDLE);
			m_ResolveCurrentLayouts.resize(numColor, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
		else
		{
			m_ResolveImages.clear();
			m_ResolveAllocations.clear();
			m_ResolveImageViews.clear();
			m_ResolveSamplers.clear();
			m_ResolveCurrentLayouts.clear();
		}

		VkSamplerCreateInfo samplerInfo
		{
			.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
			.magFilter = VK_FILTER_LINEAR,
			.minFilter = VK_FILTER_LINEAR,
			.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
			.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			.anisotropyEnable = VK_FALSE,
			.maxAnisotropy = 1.0f,
			.compareEnable = VK_FALSE,
			.compareOp = VK_COMPARE_OP_ALWAYS,
			.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK,
			.unnormalizedCoordinates = VK_FALSE
		};

		for (size_t i = 0; i < numColor; i++)
		{
			VkFormat fmt = WaffleFormatToVulkan(m_ColorAttachmentSpecs[i].TextureFormat);
			m_ColorFormats[i] = fmt;

			if (multisampled)
			{
				// MSAA storage: rendered into, resolved at end-of-pass, never sampled or transferred.
				CreateAttachment(w, h, fmt,
					VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
					m_ColorImages[i], m_ColorAllocations[i], m_ColorImageViews[i], m_SampleCount);
				m_ColorCurrentLayouts[i] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

				// Resolve target: what every consumer samples (ImGui, post chains, ReadPixel).
				CreateAttachment(w, h, fmt,
					VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
					VK_IMAGE_USAGE_SAMPLED_BIT |
					VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
					VK_IMAGE_USAGE_TRANSFER_DST_BIT,
					m_ResolveImages[i], m_ResolveAllocations[i], m_ResolveImageViews[i], VK_SAMPLE_COUNT_1_BIT);
				vkCreateSampler(dev, &samplerInfo, nullptr, &m_ResolveSamplers[i]);

				VkCommandBuffer cmd = ctx->BeginSingleTimeCommands();
				VulkanUtils::TransitionImageLayout(cmd, m_ResolveImages[i],
					VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					0, VK_ACCESS_2_SHADER_READ_BIT,
					VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
				ctx->EndSingleTimeCommands(cmd);
				m_ResolveCurrentLayouts[i] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			}
			else
			{
				CreateAttachment(w, h, fmt,
					VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
					VK_IMAGE_USAGE_SAMPLED_BIT |
					VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
					VK_IMAGE_USAGE_TRANSFER_DST_BIT,
					m_ColorImages[i], m_ColorAllocations[i], m_ColorImageViews[i], VK_SAMPLE_COUNT_1_BIT);

				// Transition to shader-read layout as initial state.
				VkCommandBuffer cmd = ctx->BeginSingleTimeCommands();
				VulkanUtils::TransitionImageLayout(cmd, m_ColorImages[i],
					VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					0, VK_ACCESS_2_SHADER_READ_BIT,
					VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
				ctx->EndSingleTimeCommands(cmd);

				m_ColorCurrentLayouts[i] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

				vkCreateSampler(dev, &samplerInfo, nullptr, &m_ColorSamplers[i]);
			}
		}

		if (m_DepthAttachmentSpec.TextureFormat != FramebufferTextureFormat::None)
		{
			m_DepthFormat = WaffleFormatToVulkan(m_DepthAttachmentSpec.TextureFormat);
			// Depth is multisampled alongside color (all attachments of a pass must match) and never resolved.
			CreateAttachment(w, h, m_DepthFormat,
				VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
				m_DepthImage, m_DepthAllocation, m_DepthView, m_SampleCount);
		}

		RegisterImGuiDescriptorSets();

		if (!m_ColorAttachmentSpecs.empty())
			m_ColorFormat = WaffleFormatToVulkan(m_ColorAttachmentSpecs[0].TextureFormat);
	}

	VkResolveModeFlagBits VulkanFramebuffer::ResolveModeForFormat(VkFormat format) const
	{
		// Integer attachments have no meaningfully averageable samples - entity picking reads one sample.
		return IsIntegerFormat(format) ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT : VK_RESOLVE_MODE_AVERAGE_BIT;
	}

	std::vector<VkRenderingAttachmentInfo> VulkanFramebuffer::BuildColorAttachments(bool clear)
	{
		auto* ctx = VulkanContext::Get();
		std::vector<VkRenderingAttachmentInfo> colorAttachments(m_ColorImages.size());
		for (size_t i = 0; i < m_ColorImages.size(); i++)
		{
			VkRenderingAttachmentInfo info
			{
				.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
				.imageView = m_ColorImageViews[i],
				.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				.resolveMode = VK_RESOLVE_MODE_NONE,
				.resolveImageView = VK_NULL_HANDLE,
				.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
				.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
				.clearValue{.color = ctx->GetClearColor()}
			};
			if (IsMultisampled())
			{
				// Hardware resolves into the single-sample image while storing the MSAA attachment.
				info.resolveMode = ResolveModeForFormat(m_ColorFormats[i]);
				info.resolveImageView = m_ResolveImageViews[i];
			}
			colorAttachments[i] = info;
		}
		return colorAttachments;
	}

	void VulkanFramebuffer::Bind()
	{
		auto* ctx = VulkanContext::Get();
		// UNDEFINED depth means no depth attachment; pipelines are created accordingly.
		ctx->SetActiveRenderingFormats(m_ColorFormats,
			(m_DepthImage != VK_NULL_HANDLE) ? m_DepthFormat : VK_FORMAT_UNDEFINED,
			m_SampleCount);

		VkCommandBuffer cmd = ctx->GetCurrentCommandBuffer();

		if (ctx->IsRenderingActive())
		{
			vkCmdEndRendering(cmd);
			ctx->SetRenderingActive(false);
		}

		// Transition color attachments using tracked layout to avoid invalid barriers.
		for (size_t i = 0; i < m_ColorImages.size(); i++)
		{
			if (m_ColorCurrentLayouts[i] != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
			{
				VulkanUtils::TransitionImageLayout(cmd, m_ColorImages[i],
					m_ColorCurrentLayouts[i],
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
					VK_ACCESS_2_SHADER_READ_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
					VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
					VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);
				m_ColorCurrentLayouts[i] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			}
		}
		// Resolve targets start the pass in color-attachment layout so the hardware resolve can write them.
		for (size_t i = 0; i < m_ResolveImages.size(); i++)
		{
			if (m_ResolveCurrentLayouts[i] != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
			{
				VulkanUtils::TransitionImageLayout(cmd, m_ResolveImages[i],
					m_ResolveCurrentLayouts[i],
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
					VK_ACCESS_2_SHADER_READ_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
					VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
					VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);
				m_ResolveCurrentLayouts[i] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			}
		}

		std::vector<VkRenderingAttachmentInfo> colorAttachments = BuildColorAttachments(m_ClearOnBegin);

		VkRenderingAttachmentInfo depthAttachment{};
		bool hasDepth = (m_DepthImage != VK_NULL_HANDLE);
		if (hasDepth)
		{
			VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
			if (VulkanUtils::HasStencilComponent(m_DepthFormat))
				aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;

			VulkanUtils::TransitionImageLayout(cmd, m_DepthImage,
				VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
				0, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
				VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
				VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
				aspectMask);

			depthAttachment =
			{
				.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
				.imageView = m_DepthView,
				.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
				.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
				.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
				.clearValue{.depthStencil{ 1.0f, 0 }}
			};
		}

		VkRenderingInfo renderingInfo
		{
			.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
			.renderArea
			{
				.offset{.x = 0, .y = 0},
				.extent{.width = m_Specification.Width, .height = m_Specification.Height}
			},
			.layerCount = 1,
			.colorAttachmentCount = static_cast<uint32_t>(colorAttachments.size()),
			.pColorAttachments = colorAttachments.empty() ? nullptr : colorAttachments.data(),
			.pDepthAttachment = hasDepth ? &depthAttachment : nullptr
		};

		vkCmdBeginRendering(cmd, &renderingInfo);
		ctx->SetRenderingActive(true);

		VkViewport vp
		{
			.x = 0.0f, .y = 0.0f,
			.width = static_cast<float>(m_Specification.Width),
			.height = static_cast<float>(m_Specification.Height),
			.minDepth = 0.0f, .maxDepth = 1.0f
		};
		VkRect2D sc
		{
			.offset{.x = 0, .y = 0},
			.extent{.width = m_Specification.Width, .height = m_Specification.Height}
		};
		ctx->SetViewport(vp, sc);
		vkCmdSetViewport(cmd, 0, 1, &vp);
		vkCmdSetScissor(cmd, 0, 1, &sc);

		m_IsRendering = true;
	}

	void VulkanFramebuffer::Unbind()
	{
		auto* ctx = VulkanContext::Get();
		VkCommandBuffer cmd = ctx->GetCurrentCommandBuffer();

		if (m_IsRendering)
		{
			// EndRendering also executes the resolve store ops when multisampled.
			vkCmdEndRendering(cmd);
			ctx->SetRenderingActive(false);
			m_IsRendering = false;
		}
		else
		{
			// Images are already in their post-pass layouts; re-transitioning would be a validation error.
			return;
		}

		if (IsMultisampled())
		{
			// MSAA images stay in COLOR_ATTACHMENT_OPTIMAL - they are never sampled and the next pass
			// picks them up there. Only the resolve targets become shader-readable.
			for (size_t i = 0; i < m_ResolveImages.size(); i++)
			{
				VulkanUtils::TransitionImageLayout(cmd, m_ResolveImages[i],
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT,
					VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
				m_ResolveCurrentLayouts[i] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			}
		}
		else
		{
			for (size_t i = 0; i < m_ColorImages.size(); i++)
			{
				VulkanUtils::TransitionImageLayout(cmd, m_ColorImages[i],
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT,
					VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
				m_ColorCurrentLayouts[i] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			}
		}

		auto swapExtent = ctx->GetSwapChainExtent();
		VkViewport vp
		{
			.x = 0.0f,
			.y = static_cast<float>(swapExtent.height),
			.width = static_cast<float>(swapExtent.width),
			.height = -static_cast<float>(swapExtent.height),
			.minDepth = 0.0f, .maxDepth = 1.0f
		};
		VkRect2D sc{ .offset{.x = 0, .y = 0}, .extent = swapExtent };
		ctx->SetViewport(vp, sc);
		vkCmdSetViewport(cmd, 0, 1, &vp);
		vkCmdSetScissor(cmd, 0, 1, &sc);
	}

	void VulkanFramebuffer::Resize(uint32_t width, uint32_t height)
	{
		m_Specification.Width = width;
		m_Specification.Height = height;
		Invalidate();
	}

	void VulkanFramebuffer::SetSampleCount(uint32_t samples)
	{
		samples = RenderCommand::ClampSampleCount(samples);
		if ((uint32_t)m_SampleCount == samples)
			return;

		m_Specification.Samples = samples;
		Invalidate();
	}

	int VulkanFramebuffer::ReadPixel(uint32_t attachmentIndex, int x, int y)
	{
		if (attachmentIndex >= m_ColorImages.size())
			return -1;
		if (m_ColorAttachmentSpecs[attachmentIndex].TextureFormat
			!= FramebufferTextureFormat::RED_INTEGER)
		{
			WF_CORE_WARN("VulkanFramebuffer::ReadPixel currently only supports RED_INTEGER attachments");
			return -1;
		}

		// Multisampled targets cannot be copied directly - read from the resolved single-sample image.
		VkImage sourceImage = GetAttachmentImage(attachmentIndex);
		std::vector<VkImageLayout>* trackedLayouts = IsMultisampled()
			? &m_ResolveCurrentLayouts
			: &m_ColorCurrentLayouts;

		auto* ctx = VulkanContext::Get();
		VkDevice dev = ctx->GetDevice();
		VmaAllocator allocator = ctx->GetVmaAllocator();

		bool wasRenderingActive = ctx->IsRenderingActive();
		VkCommandBuffer cmd = ctx->GetCurrentCommandBuffer();

		if (wasRenderingActive)
		{
			vkCmdEndRendering(cmd);
			ctx->SetRenderingActive(false);

			VulkanUtils::TransitionImageLayout(cmd, sourceImage,
				(*trackedLayouts)[attachmentIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
				VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
			(*trackedLayouts)[attachmentIndex] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		}
		else
		{
			if (dev != VK_NULL_HANDLE)
				vkDeviceWaitIdle(dev);

			cmd = ctx->BeginSingleTimeCommands();

			// Use tracked layout as source to avoid invalid barrier (e.g. SHADER_READ_ONLY after Unbind).
			VkImageLayout sourceLayout = (*trackedLayouts)[attachmentIndex];
			VulkanUtils::TransitionImageLayout(cmd, sourceImage,
				sourceLayout,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT,
				VK_ACCESS_2_TRANSFER_READ_BIT,
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
				VK_PIPELINE_STAGE_2_TRANSFER_BIT);
			(*trackedLayouts)[attachmentIndex] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		}

		// Created once and reused: ReadPixel runs per frame while the mouse hovers the viewport,
			// so a per-call VMA create/destroy is pure overhead.
		if (m_PixelStaging == VK_NULL_HANDLE)
		{
			VulkanUtils::CreateBuffer(allocator,
				sizeof(int32_t),
				VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VMA_MEMORY_USAGE_AUTO,
				m_PixelStaging, m_PixelStagingAllocation,
				VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
		}
		VkBuffer staging = m_PixelStaging;
		VmaAllocation stagingAllocation = m_PixelStagingAllocation;

		int actualY = y;

		VkBufferImageCopy region
		{
			.bufferOffset = 0,
			.bufferRowLength = 0,
			.bufferImageHeight = 0,
			.imageSubresource
			{
				.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
				.mipLevel = 0,
				.baseArrayLayer = 0,
				.layerCount = 1
			},
			.imageOffset{.x = x, .y = actualY, .z = 0},
			.imageExtent{.width = 1, .height = 1, .depth = 1}
		};

		vkCmdCopyImageToBuffer(cmd, sourceImage,
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &region);

		if (wasRenderingActive)
		{
			VulkanUtils::TransitionImageLayout(cmd, sourceImage,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_ACCESS_2_TRANSFER_READ_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
				VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);
			(*trackedLayouts)[attachmentIndex] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

			if (dev != VK_NULL_HANDLE)
				vkDeviceWaitIdle(dev);

			vkEndCommandBuffer(cmd);

			VkSubmitInfo submitInfo
			{
				.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
				.commandBufferCount = 1,
				.pCommandBuffers = &cmd
			};

			vkQueueSubmit(ctx->GetGraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE);
			vkQueueWaitIdle(ctx->GetGraphicsQueue());

			VkCommandBufferBeginInfo beginInfo
			{
				.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
				.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
			};
			vkBeginCommandBuffer(cmd, &beginInfo);

			// Resume dynamic rendering with LOAD_OP_LOAD to preserve rendered content.
			std::vector<VkRenderingAttachmentInfo> colorAttachments = BuildColorAttachments(false);

			VkRenderingAttachmentInfo depthAttachment{};
			bool hasDepth = (m_DepthImage != VK_NULL_HANDLE);
			if (hasDepth)
			{
				depthAttachment =
				{
					.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
					.imageView = m_DepthView,
					.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
					.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
					.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
					.clearValue{.depthStencil{ 1.0f, 0 }}
				};
			}

			VkRenderingInfo renderingInfo
			{
				.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
				.renderArea
				{
					.offset{.x = 0, .y = 0},
					.extent{.width = m_Specification.Width, .height = m_Specification.Height}
				},
				.layerCount = 1,
				.colorAttachmentCount = static_cast<uint32_t>(colorAttachments.size()),
				.pColorAttachments = colorAttachments.data(),
				.pDepthAttachment = hasDepth ? &depthAttachment : nullptr
			};

			vkCmdBeginRendering(cmd, &renderingInfo);
			ctx->SetRenderingActive(true);
		}
		else
		{
			VulkanUtils::TransitionImageLayout(cmd, sourceImage,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_ACCESS_2_TRANSFER_READ_BIT, VK_ACCESS_2_SHADER_READ_BIT,
				VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
			(*trackedLayouts)[attachmentIndex] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

			ctx->EndSingleTimeCommands(cmd);
		}

		VmaAllocationInfo allocInfo{};
		vmaGetAllocationInfo(allocator, stagingAllocation, &allocInfo);
		int result = *reinterpret_cast<int32_t*>(allocInfo.pMappedData);

		return result;
	}

	void VulkanFramebuffer::ClearAttachment(uint32_t attachmentIndex, int value)
	{
		if (attachmentIndex >= m_ColorImages.size())
			return;

		auto* ctx = VulkanContext::Get();

		if (ctx->IsRenderingActive())
		{
			VkCommandBuffer cmd = ctx->GetCurrentCommandBuffer();

			VkClearAttachment clearAttachment{};
			clearAttachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			clearAttachment.colorAttachment = attachmentIndex;
			clearAttachment.clearValue.color.int32[0] = value;

			VkClearRect clearRect{};
			clearRect.rect.offset = { 0, 0 };
			clearRect.rect.extent = { m_Specification.Width, m_Specification.Height };
			clearRect.baseArrayLayer = 0;
			clearRect.layerCount = 1;

			vkCmdClearAttachments(cmd, 1, &clearAttachment, 1, &clearRect);
		}
		else
		{
			VkCommandBuffer cmd = ctx->BeginSingleTimeCommands();

			VulkanUtils::TransitionImageLayout(cmd, m_ColorImages[attachmentIndex],
				m_ColorCurrentLayouts[attachmentIndex], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_ACCESS_2_SHADER_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT);

			VkClearColorValue clearVal{};
			clearVal.int32[0] = value;

			VkImageSubresourceRange range
			{
				.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
				.baseMipLevel = 0,
				.levelCount = 1,
				.baseArrayLayer = 0,
				.layerCount = 1
			};

			vkCmdClearColorImage(cmd, m_ColorImages[attachmentIndex],
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearVal, 1, &range);

			VulkanUtils::TransitionImageLayout(cmd, m_ColorImages[attachmentIndex],
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT,
				VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
			m_ColorCurrentLayouts[attachmentIndex] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

			ctx->EndSingleTimeCommands(cmd);
		}
	}

	void* VulkanFramebuffer::GetImGuiAttachmentId(uint32_t index) const
	{
		WF_CORE_ASSERT(index < m_ColorImageViews.size());
		if (index >= m_ColorImGuiDescriptorSets.size() || !m_ColorImGuiDescriptorSets[index])
		{
			if (ImGui::GetCurrentContext() && ImGui::GetIO().BackendRendererUserData)
			{
				VkImageView view = GetAttachmentView(index);
				VkSampler sampler = GetAttachmentSampler(index);

				if (m_ColorImGuiDescriptorSets.size() <= index)
					const_cast<VulkanFramebuffer*>(this)->m_ColorImGuiDescriptorSets.resize(m_ColorImages.size(), VK_NULL_HANDLE);

				const_cast<VulkanFramebuffer*>(this)->m_ColorImGuiDescriptorSets[index] =
					ImGui_ImplVulkan_AddTexture(
						sampler,
						view,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			}
		}
		return (index < m_ColorImGuiDescriptorSets.size()) ? (void*)m_ColorImGuiDescriptorSets[index] : nullptr;
	}

	void VulkanFramebuffer::CreateAttachment(uint32_t width, uint32_t height,
		VkFormat format, VkImageUsageFlags usage,
		VkImage& outImage, VmaAllocation& outAllocation, VkImageView& outView,
		VkSampleCountFlagBits samples)
	{
		auto* ctx = VulkanContext::Get();
		VkDevice dev = ctx->GetDevice();

		VkImageAspectFlags aspect = VulkanUtils::HasDepthComponent(format)
			? VK_IMAGE_ASPECT_DEPTH_BIT
			: VK_IMAGE_ASPECT_COLOR_BIT;
		if (VulkanUtils::HasStencilComponent(format))
			aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;

		VulkanUtils::CreateImage(ctx->GetVmaAllocator(),
			width, height, format, VK_IMAGE_TILING_OPTIMAL,
			usage, VMA_MEMORY_USAGE_AUTO,
			outImage, outAllocation, 0, samples);

		outView = VulkanUtils::CreateImageView(dev, outImage, format, aspect);
	}

	void VulkanFramebuffer::RegisterImGuiDescriptorSets()
	{
		if (!ImGui::GetCurrentContext() || !ImGui::GetIO().BackendRendererUserData) return;

		for (size_t i = 0; i < m_ColorImages.size(); i++)
		{
			if (m_ColorImGuiDescriptorSets[i])
				ImGui_ImplVulkan_RemoveTexture(m_ColorImGuiDescriptorSets[i]);

			m_ColorImGuiDescriptorSets[i] = ImGui_ImplVulkan_AddTexture(
				GetAttachmentSampler(i),
				GetAttachmentView(i),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
	}

	void VulkanFramebuffer::CleanupAttachments()
	{
		auto* ctx = VulkanContext::Get();
		if (!ctx) return;
		VkDevice dev = ctx->GetDevice();
		if (dev != VK_NULL_HANDLE)
			vkDeviceWaitIdle(dev);

		VmaAllocator allocator = ctx->GetVmaAllocator();
		bool hasBackendData = ImGui::GetCurrentContext() && ImGui::GetIO().BackendRendererUserData;
		for (size_t i = 0; i < m_ColorImages.size(); i++)
		{
			if (i < m_ColorImGuiDescriptorSets.size() && m_ColorImGuiDescriptorSets[i])
			{
				if (hasBackendData)
					ImGui_ImplVulkan_RemoveTexture(m_ColorImGuiDescriptorSets[i]);
			}
			if (i < m_ColorSamplers.size() && m_ColorSamplers[i])
				vkDestroySampler(dev, m_ColorSamplers[i], nullptr);
			if (i < m_ColorImageViews.size() && m_ColorImageViews[i])
				vkDestroyImageView(dev, m_ColorImageViews[i], nullptr);
			if (i < m_ColorImages.size() && m_ColorImages[i])
				vmaDestroyImage(allocator, m_ColorImages[i], m_ColorAllocations[i]);

			// Resolve-side resources (multisampled targets only)
			if (i < m_ResolveImageViews.size() && m_ResolveImageViews[i])
				vkDestroyImageView(dev, m_ResolveImageViews[i], nullptr);
			if (i < m_ResolveSamplers.size() && m_ResolveSamplers[i])
				vkDestroySampler(dev, m_ResolveSamplers[i], nullptr);
			if (i < m_ResolveImages.size() && m_ResolveImages[i])
				vmaDestroyImage(allocator, m_ResolveImages[i], m_ResolveAllocations[i]);
		}
		m_ColorImages.clear();
		m_ColorAllocations.clear();
		m_ColorImageViews.clear();
		m_ColorSamplers.clear();
		m_ColorImGuiDescriptorSets.clear();
		m_ColorCurrentLayouts.clear();

		m_ResolveImages.clear();
		m_ResolveAllocations.clear();
		m_ResolveImageViews.clear();
		m_ResolveSamplers.clear();
		m_ResolveCurrentLayouts.clear();

		if (m_DepthImage)
		{
			if (m_DepthView)
				vkDestroyImageView(dev, m_DepthView, nullptr);
			vmaDestroyImage(allocator, m_DepthImage, m_DepthAllocation);
			m_DepthImage = VK_NULL_HANDLE;
			m_DepthAllocation = VK_NULL_HANDLE;
			m_DepthView = VK_NULL_HANDLE;
		}
	}
}
