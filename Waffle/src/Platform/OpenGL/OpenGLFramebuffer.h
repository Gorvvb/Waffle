#pragma once

#include "Waffle/Renderer/Framebuffer.h"

namespace Waffle {

	class OpenGLFrameBuffer : public Framebuffer
	{
	private:
		uint32_t m_RendererID = 0;
		FramebufferSpecification m_Specification;

		std::vector<FramebufferTextureSpecification> m_ColorAttachmentSpecifications;
		FramebufferTextureSpecification m_DepthAttachmentSpecification = FramebufferTextureFormat::None;

		std::vector<uint32_t> m_ColorAttachments;
		uint32_t m_DepthAttachment = 0;

		// MSAA resolve: single-sample mirror of the color attachments (no depth). Every consumer
		// (ImGui display, ReadPixel, post-processing input) reads resolved data, never the raw MSAA attachment.
		uint32_t m_ResolveRendererID = 0;
		std::vector<uint32_t> m_ResolveColorAttachments;
		mutable bool m_ResolveDirty = false;

		// Private helper doubles as the Framebuffer interface override (virtuals may be private).
		virtual bool IsMultisampled() const override { return m_Specification.Samples > 1; }
		// Blits the multisampled color attachments into the single-sample mirror if their content changed since the last resolve.
		void ResolveIfNeeded() const;
		void DeleteResolveTarget();
	public:
		OpenGLFrameBuffer(const FramebufferSpecification& spec);
		virtual ~OpenGLFrameBuffer() override;

		// Owns raw GL handles - copying would double-delete them.
		OpenGLFrameBuffer(const OpenGLFrameBuffer&) = delete;
		OpenGLFrameBuffer& operator=(const OpenGLFrameBuffer&) = delete;

		void Invalidate();

		virtual void Bind() override;
		virtual void Unbind() override;

		virtual void Resize(uint32_t width, uint32_t height) override;
		virtual void SetSampleCount(uint32_t samples) override;
		virtual uint32_t GetSampleCount() const override { return m_Specification.Samples; }

		virtual int ReadPixel(uint32_t attachmentIndex, int x, int y) override;
		virtual std::vector<uint8_t> ReadAttachmentRGBA8(uint32_t attachmentIndex = 0) override;

		virtual void ClearAttachment(uint32_t attachmentIndex, int value) override;

		virtual void* GetImGuiAttachmentId(uint32_t index = 0) const override
		{
			if (index >= m_ColorAttachments.size())
				return nullptr;
			ResolveIfNeeded();
			return (void*)(uintptr_t)(IsMultisampled() ? m_ResolveColorAttachments[index] : m_ColorAttachments[index]);
		}

		// Raw GL texture name of a color attachment (resolved data when multisampled) - Platform/OpenGL use only (e.g. sampling in post-processing).
		uint32_t GetColorAttachmentGLHandle(uint32_t index = 0) const
		{
			if (index >= m_ColorAttachments.size())
				return 0;
			ResolveIfNeeded();
			return IsMultisampled() ? m_ResolveColorAttachments[index] : m_ColorAttachments[index];
		}

		virtual const FramebufferSpecification& GetSpecification() const override { return m_Specification; }
	};
}
