#pragma once

#include "Waffle/Renderer/Framebuffer.h"

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <Volk/volk.h>
#include <vma/vk_mem_alloc.h>
#include <vector>

namespace Waffle {

	// VulkanFramebuffer
	class VulkanFramebuffer : public Framebuffer
	{
	public:
		explicit VulkanFramebuffer(const FramebufferSpecification& spec);
		virtual ~VulkanFramebuffer();

		// Owns raw Vulkan handles - copying would double-destroy them.
		VulkanFramebuffer(const VulkanFramebuffer&) = delete;
		VulkanFramebuffer& operator=(const VulkanFramebuffer&) = delete;

		void Invalidate();

		void SetClearOnBegin(bool clear) { m_ClearOnBegin = clear; }

		virtual void Bind()   override;
		virtual void Unbind() override;

		virtual void Resize(uint32_t width, uint32_t height) override;
		virtual void SetSampleCount(uint32_t samples) override;
		virtual uint32_t GetSampleCount() const override { return (uint32_t)m_SampleCount; }
		virtual bool IsMultisampled() const override { return m_SampleCount != VK_SAMPLE_COUNT_1_BIT; }

		virtual int  ReadPixel(uint32_t attachmentIndex, int x, int y) override;
		virtual void ClearAttachment(uint32_t attachmentIndex, int value) override;

		virtual void* GetImGuiAttachmentId(uint32_t index = 0) const override;

		virtual const FramebufferSpecification& GetSpecification() const override { return m_Specification; }

		// Raw Vulkan handles. When multisampled, the sampled/attachment-facing handles below resolve to the
		// single-sample resolve images - rendering writes into the MSAA images, consumers read the resolved ones.
		VkImage     GetColorAttachmentImage(uint32_t index = 0) const { return m_ColorImages[index]; }
		VkImageView GetColorAttachmentView(uint32_t index = 0) const { return m_ColorImageViews[index]; }
		VkSampler   GetColorAttachmentSampler(uint32_t index = 0) const
		{
			return (index < m_ColorSamplers.size()) ? m_ColorSamplers[index] : VK_NULL_HANDLE;
		}
		// Attachment-facing variants used by sampling consumers (post chains, ReadPixel, ImGui).
		VkImage     GetAttachmentImage(uint32_t index = 0) const
		{
			return IsMultisampled() ? m_ResolveImages[index] : m_ColorImages[index];
		}
		VkImageView GetAttachmentView(uint32_t index = 0) const
		{
			return IsMultisampled() ? m_ResolveImageViews[index] : m_ColorImageViews[index];
		}
		VkSampler   GetAttachmentSampler(uint32_t index = 0) const
		{
			if (IsMultisampled())
				return (index < m_ResolveSamplers.size()) ? m_ResolveSamplers[index] : VK_NULL_HANDLE;
			return (index < m_ColorSamplers.size()) ? m_ColorSamplers[index] : VK_NULL_HANDLE;
		}
		VkFormat    GetColorFormat() const { return m_ColorFormat; }
		VkFormat    GetDepthFormat() const { return m_DepthFormat; }
		VkSampleCountFlagBits GetSampleCountBits() const { return m_SampleCount; }

	private:
		void CreateAttachment(uint32_t width, uint32_t height,
			VkFormat format, VkImageUsageFlags usage,
			VkImage& outImage, VmaAllocation& outAllocation, VkImageView& outView,
			VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);
		void RegisterImGuiDescriptorSets();
		void CleanupAttachments();
		// Builds the color VkRenderingAttachmentInfos shared by Bind and ReadPixel's render restart.
		std::vector<VkRenderingAttachmentInfo> BuildColorAttachments(bool clear);
		VkResolveModeFlagBits ResolveModeForFormat(VkFormat format) const;

		FramebufferSpecification m_Specification;

		std::vector<FramebufferTextureSpecification> m_ColorAttachmentSpecs;
		FramebufferTextureSpecification              m_DepthAttachmentSpec;

		// Color attachments (MSAA storage when Samples > 1)
		std::vector<VkImage>       m_ColorImages;
		std::vector<VmaAllocation> m_ColorAllocations;
		std::vector<VkImageView>   m_ColorImageViews;
		std::vector<VkSampler>     m_ColorSamplers;

		// Single-sample resolve targets for the color attachments (only allocated when multisampled).
		std::vector<VkImage>       m_ResolveImages;
		std::vector<VmaAllocation> m_ResolveAllocations;
		std::vector<VkImageView>   m_ResolveImageViews;
		std::vector<VkSampler>     m_ResolveSamplers;
		std::vector<VkImageLayout> m_ResolveCurrentLayouts;

		// ImGui descriptor sets (returned by GetImGuiAttachmentId; bound to the resolve images when multisampled)
		std::vector<VkDescriptorSet> m_ColorImGuiDescriptorSets;
		std::vector<VkImageLayout> m_ColorCurrentLayouts;

		// Depth attachment (multisampled together with color; never resolved)
		VkImage       m_DepthImage      = VK_NULL_HANDLE;
		VmaAllocation m_DepthAllocation = VK_NULL_HANDLE;

		// Persistent 4-byte staging buffer for ReadPixel (created on first use, reused every call).
		VkBuffer m_PixelStaging = VK_NULL_HANDLE;
		VmaAllocation m_PixelStagingAllocation = VK_NULL_HANDLE;
		VkImageView   m_DepthView       = VK_NULL_HANDLE;

		VkSampleCountFlagBits m_SampleCount = VK_SAMPLE_COUNT_1_BIT;
		VkFormat m_ColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
		std::vector<VkFormat> m_ColorFormats;
		VkFormat m_DepthFormat = VK_FORMAT_D24_UNORM_S8_UINT;

		bool m_ClearOnBegin = true;
		bool m_IsRendering = false;
	};
}
