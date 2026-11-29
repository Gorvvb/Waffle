#include "wfpch.h"
#include "OpenGLFramebuffer.h"

#include <glad/glad.h>

#include "Waffle/Renderer/RenderCommand.h"

namespace Waffle {

	namespace Utils {

		static GLenum TextureTarget(bool multisampled)
		{
			return multisampled ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;
		}

		static void CreateTextures(bool multisampled, uint32_t* outID, uint32_t count)
		{
			glCreateTextures(TextureTarget(multisampled), count, outID);
		}

		static void BindTexture(bool multisampled, uint32_t id)
		{
			glBindTexture(TextureTarget(multisampled), id);
		}

		static void AttachColorTexture(uint32_t id, int samples, GLenum internalFormat, GLenum format, uint32_t width, uint32_t height, int index)
		{
			bool multisampled = samples > 1;
			if (multisampled)
			{
				glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples, internalFormat, width, height, GL_FALSE);
			}
			else
			{
				GLenum dataType = (format == GL_RED_INTEGER) ? GL_INT
					: (internalFormat == GL_RGBA16F) ? GL_FLOAT
					: GL_UNSIGNED_BYTE;
				glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, width, height, 0, format, dataType, nullptr);

				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}

			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + index, TextureTarget(multisampled), id, 0);
		}

		static void AttachDepthTexture(uint32_t id, int samples, GLenum format, GLenum attachmentType, uint32_t width, uint32_t height)
		{
			bool multisampled = samples > 1;
			if (multisampled)
			{
				glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples, format, width, height, GL_FALSE);
			}
			else
			{
				glTexStorage2D(GL_TEXTURE_2D, 1, format, width, height);

				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}

			glFramebufferTexture2D(GL_FRAMEBUFFER, attachmentType, TextureTarget(multisampled), id, 0);
		}

		static bool IsDepthFormat(FramebufferTextureFormat format)
		{
			switch (format)
			{
				case FramebufferTextureFormat::DEPTH24STENCIL8: return true;
			}
			return false;
		}

		static GLenum WaffleFramebufferTextureFormatToOpenGL(FramebufferTextureFormat format)
		{
			switch (format)
			{
				case Waffle::FramebufferTextureFormat::RGBA8:		return GL_RGBA8;
				case Waffle::FramebufferTextureFormat::RGBA16F:		return GL_RGBA16F;
				case Waffle::FramebufferTextureFormat::RED_INTEGER: return GL_RED_INTEGER;
			}

			WF_CORE_ASSERT(false);
			return 0;
		}
	}

	OpenGLFrameBuffer::OpenGLFrameBuffer(const FramebufferSpecification& spec)
		: m_Specification(spec)
	{
		for (auto format : m_Specification.Attachments.Attachments)
		{
			if (!Utils::IsDepthFormat(format.TextureFormat))
				m_ColorAttachmentSpecifications.emplace_back(format);
			else
				m_DepthAttachmentSpecification = format;
		}

		Invalidate();
	}

	OpenGLFrameBuffer::~OpenGLFrameBuffer()
	{
		glDeleteFramebuffers(1, &m_RendererID);
		glDeleteTextures(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
		glDeleteTextures(1, &m_DepthAttachment);
		DeleteResolveTarget();
	}

	void OpenGLFrameBuffer::DeleteResolveTarget()
	{
		if (m_ResolveRendererID)
		{
			glDeleteFramebuffers(1, &m_ResolveRendererID);
			m_ResolveRendererID = 0;
		}
		if (!m_ResolveColorAttachments.empty())
		{
			glDeleteTextures(static_cast<GLsizei>(m_ResolveColorAttachments.size()), m_ResolveColorAttachments.data());
			m_ResolveColorAttachments.clear();
		}
		m_ResolveDirty = false;
	}

	void OpenGLFrameBuffer::Invalidate()
	{
		if (m_RendererID)
		{
			glDeleteFramebuffers(1, &m_RendererID);
			glDeleteTextures(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
			glDeleteTextures(1, &m_DepthAttachment);

			m_ColorAttachments.clear();
			m_DepthAttachment = 0;
		}
		DeleteResolveTarget();

		glCreateFramebuffers(1, &m_RendererID);
		glBindFramebuffer(GL_FRAMEBUFFER, m_RendererID);

		bool multisample = m_Specification.Samples > 1;

		// Attachments
		if (m_ColorAttachmentSpecifications.size())
		{
			m_ColorAttachments.resize(m_ColorAttachmentSpecifications.size());
			Utils::CreateTextures(multisample, m_ColorAttachments.data(), static_cast<GLsizei>(m_ColorAttachments.size()));

			for (size_t i = 0; i < m_ColorAttachments.size(); i++)
			{
				Utils::BindTexture(multisample, m_ColorAttachments[i]);
				switch (m_ColorAttachmentSpecifications[i].TextureFormat)
				{
				case FramebufferTextureFormat::RGBA8:
					Utils::AttachColorTexture(m_ColorAttachments[i], m_Specification.Samples, GL_RGBA8, GL_RGBA, m_Specification.Width, m_Specification.Height, (int)i);
					break;
				case FramebufferTextureFormat::RGBA16F:
					Utils::AttachColorTexture(m_ColorAttachments[i], m_Specification.Samples, GL_RGBA16F, GL_RGBA, m_Specification.Width, m_Specification.Height, (int)i);
					break;
				case FramebufferTextureFormat::RED_INTEGER:
					Utils::AttachColorTexture(m_ColorAttachments[i], m_Specification.Samples, GL_R32I, GL_RED_INTEGER, m_Specification.Width, m_Specification.Height, (int)i);
					break;
				}
			}
		}

		if (m_DepthAttachmentSpecification.TextureFormat != FramebufferTextureFormat::None)
		{
			Utils::CreateTextures(multisample, &m_DepthAttachment, 1);
			Utils::BindTexture(multisample, m_DepthAttachment);
			switch (m_DepthAttachmentSpecification.TextureFormat)
			{
				case FramebufferTextureFormat::DEPTH24STENCIL8:
					Utils::AttachDepthTexture(m_DepthAttachment, m_Specification.Samples, GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, m_Specification.Width, m_Specification.Height);
					break;
			}
		}

		if (m_ColorAttachments.size() > 1)
		{
			WF_CORE_ASSERT(m_ColorAttachments.size() <= 4);
			GLenum buffers[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3 };
			glNamedFramebufferDrawBuffers(m_RendererID, static_cast<GLsizei>(m_ColorAttachments.size()), buffers);
		}
		else if (m_ColorAttachments.empty())
		{
			// Only depth-pass
			glNamedFramebufferDrawBuffer(m_RendererID, GL_NONE);
		}

		GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		if (status != GL_FRAMEBUFFER_COMPLETE)
		{
			WF_CORE_ERROR("Framebuffer is incomplete (status 0x{0:X}) - {1}x{2}, {3} sample(s)", status, m_Specification.Width, m_Specification.Height, m_Specification.Samples);
			// A failed MSAA configuration is the usual cause; retry once single-sampled instead of leaving a dead target bound.
			if (multisample)
			{
				WF_CORE_ERROR("Falling back to 1 sample");
				m_Specification.Samples = 1;
				Invalidate();
				return;
			}
		}

		// Single-sample resolve mirror for multisampled targets. Depth is never resolved (nothing samples it afterwards).
		if (multisample && !m_ColorAttachmentSpecifications.empty())
		{
			glCreateFramebuffers(1, &m_ResolveRendererID);
			glBindFramebuffer(GL_FRAMEBUFFER, m_ResolveRendererID);

			m_ResolveColorAttachments.resize(m_ColorAttachmentSpecifications.size());
			glCreateTextures(GL_TEXTURE_2D, static_cast<GLsizei>(m_ResolveColorAttachments.size()), m_ResolveColorAttachments.data());
			for (size_t i = 0; i < m_ResolveColorAttachments.size(); i++)
			{
				glBindTexture(GL_TEXTURE_2D, m_ResolveColorAttachments[i]);
				switch (m_ColorAttachmentSpecifications[i].TextureFormat)
				{
				case FramebufferTextureFormat::RGBA8:
					Utils::AttachColorTexture(m_ResolveColorAttachments[i], 1, GL_RGBA8, GL_RGBA, m_Specification.Width, m_Specification.Height, (int)i);
					break;
				case FramebufferTextureFormat::RGBA16F:
					Utils::AttachColorTexture(m_ResolveColorAttachments[i], 1, GL_RGBA16F, GL_RGBA, m_Specification.Width, m_Specification.Height, (int)i);
					break;
				case FramebufferTextureFormat::RED_INTEGER:
					Utils::AttachColorTexture(m_ResolveColorAttachments[i], 1, GL_R32I, GL_RED_INTEGER, m_Specification.Width, m_Specification.Height, (int)i);
					break;
				}
			}

			if (m_ResolveColorAttachments.size() > 1)
			{
				GLenum buffers[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3 };
				glNamedFramebufferDrawBuffers(m_ResolveRendererID, static_cast<GLsizei>(m_ResolveColorAttachments.size()), buffers);
			}

			if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
				WF_CORE_ERROR("Resolve framebuffer is incomplete - MSAA reads will fall back to stale data");
		}

		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		m_ResolveDirty = true;
	}

	void OpenGLFrameBuffer::Bind()
	{
		glBindFramebuffer(GL_FRAMEBUFFER, m_RendererID);
		glViewport(0, 0, m_Specification.Width, m_Specification.Height);

		// GL_MULTISAMPLE gates multisample rasterization into the attached MSAA textures; it is global state, so toggle it per target.
		if (IsMultisampled())
			glEnable(GL_MULTISAMPLE);
		else
			glDisable(GL_MULTISAMPLE);

		m_ResolveDirty = true;
	}

	void OpenGLFrameBuffer::Unbind()
	{
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
	}

	void OpenGLFrameBuffer::Resize(uint32_t width, uint32_t height)
	{
		m_Specification.Width = width;
		m_Specification.Height = height;

		Invalidate();
	}

	void OpenGLFrameBuffer::SetSampleCount(uint32_t samples)
	{
		samples = RenderCommand::ClampSampleCount(samples);
		if (m_Specification.Samples == samples)
			return;

		m_Specification.Samples = samples;
		Invalidate();
	}

	void OpenGLFrameBuffer::ResolveIfNeeded() const
	{
		if (!IsMultisampled() || !m_ResolveDirty || m_ResolveColorAttachments.empty())
			return;

		// Resolve outside the caller's framebuffer bindings, then restore them - this can run while
		// another pass is active (post chains bind the resolved attachment as a texture mid-pass).
		GLint previousReadFBO = 0, previousDrawFBO = 0;
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFBO);
		glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFBO);

		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_RendererID);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_ResolveRendererID);

		GLint width = (GLint)m_Specification.Width;
		GLint height = (GLint)m_Specification.Height;
		for (size_t i = 0; i < m_ResolveColorAttachments.size(); i++)
		{
			glReadBuffer(GL_COLOR_ATTACHMENT0 + (GLenum)i);
			glDrawBuffer(GL_COLOR_ATTACHMENT0 + (GLenum)i);
			// GL_NEAREST is required for integer attachments; it is also the documented resolve filter.
			glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		}

		glBindFramebuffer(GL_READ_FRAMEBUFFER, previousReadFBO);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
		m_ResolveDirty = false;
	}

	int OpenGLFrameBuffer::ReadPixel(uint32_t attachmentIndex, int x, int y)
	{
		// Hard bounds check - the old assert compiled out in release, leaving an unchecked vector index.
		if (attachmentIndex >= m_ColorAttachments.size())
			return -1;

		// glReadPixels cannot read a multisampled buffer; resolve first, then read the single-sample mirror.
		ResolveIfNeeded();
		if (IsMultisampled() && m_ResolveRendererID == 0)
			return -1; // resolve target failed to create at Invalidate time - nothing readable

		GLint previousFBO = 0;
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousFBO);

		GLuint readFBO = IsMultisampled() ? m_ResolveRendererID : m_RendererID;
		glBindFramebuffer(GL_READ_FRAMEBUFFER, readFBO);
		glReadBuffer(GL_COLOR_ATTACHMENT0 + attachmentIndex);

		int pixelData = -1;
		if (m_ColorAttachmentSpecifications[attachmentIndex].TextureFormat == FramebufferTextureFormat::RED_INTEGER)
		{
			glReadPixels(x, y, 1, 1, GL_RED_INTEGER, GL_INT, &pixelData);
		}
		else
		{
			// Reading an RGBA8 attachment as RED_INTEGER/INT is invalid - read as RGBA/UNSIGNED_BYTE instead.
			unsigned char rgba[4] = { 0, 0, 0, 0 };
			glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
			pixelData = rgba[0];
		}

		// Read-buffer state is per FBO; restoring GL_BACK here raised GL_INVALID_OPERATION.
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, previousFBO);
		return pixelData;
	}

	std::vector<uint8_t> OpenGLFrameBuffer::ReadAttachmentRGBA8(uint32_t attachmentIndex)
	{
		if (attachmentIndex >= m_ColorAttachments.size())
			return {};
		// Only 8-bit UNORM attachments read as RGBA/UNSIGNED_BYTE.
		if (m_ColorAttachmentSpecifications[attachmentIndex].TextureFormat != FramebufferTextureFormat::RGBA8)
		{
			WF_CORE_WARN("ReadAttachmentRGBA8 only supports RGBA8 attachments");
			return {};
		}

		// glReadPixels cannot read a multisampled buffer - resolve first, then read the mirror.
		ResolveIfNeeded();
		GLuint readFBO = IsMultisampled() ? m_ResolveRendererID : m_RendererID;
		if (IsMultisampled() && readFBO == 0)
			return {};

		GLint previousFBO = 0;
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousFBO);

		glBindFramebuffer(GL_READ_FRAMEBUFFER, readFBO);
		glReadBuffer(GL_COLOR_ATTACHMENT0 + attachmentIndex);

		std::vector<uint8_t> pixels((size_t)m_Specification.Width * m_Specification.Height * 4);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glReadPixels(0, 0, m_Specification.Width, m_Specification.Height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
		glPixelStorei(GL_PACK_ALIGNMENT, 4);

		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, previousFBO);

		// GL's readback is bottom-up; flip rows so row 0 is the top of the image.
		const uint32_t width = m_Specification.Width;
		const uint32_t height = m_Specification.Height;
		const size_t rowSize = (size_t)width * 4;
		std::vector<uint8_t> flipped(pixels.size());
		for (uint32_t y = 0; y < height; y++)
		{
			memcpy(&flipped[(size_t)y * rowSize], &pixels[(size_t)(height - 1 - y) * rowSize], rowSize);
		}
		return flipped;
	}

	void OpenGLFrameBuffer::ClearAttachment(uint32_t attachmentIndex, int value)
	{
		if (attachmentIndex >= m_ColorAttachments.size())
			return;

		auto& spec = m_ColorAttachmentSpecifications[attachmentIndex];
		if (spec.TextureFormat == FramebufferTextureFormat::RED_INTEGER)
		{
			glClearNamedFramebufferiv(m_RendererID, GL_COLOR, (GLint)attachmentIndex, &value);
		}
		else if (IsMultisampled())
		{
			// glClearTexImage cannot clear multisample textures - clear through the framebuffer instead.
			// Decode the packed value the same way the single-sample path encodes it.
			float rgba[4] = {
				(float)(value & 0xFF) / 255.0f,
				(float)((value >> 8) & 0xFF) / 255.0f,
				(float)((value >> 16) & 0xFF) / 255.0f,
				(float)((value >> 24) & 0xFF) / 255.0f
			};
			glClearNamedFramebufferfv(m_RendererID, GL_COLOR, (GLint)attachmentIndex, rgba);
			m_ResolveDirty = true;
		}
		else
		{
			// glClearTexImage wants a transfer format/type (GL_RGBA/GL_UNSIGNED_BYTE), not the internal format.
			uint32_t rgba = 0;
			unsigned char* c = (unsigned char*)&rgba;
			c[0] = (unsigned char)(value & 0xFF);
			c[1] = (unsigned char)((value >> 8) & 0xFF);
			c[2] = (unsigned char)((value >> 16) & 0xFF);
			c[3] = (unsigned char)((value >> 24) & 0xFF);
			glClearTexImage(m_ColorAttachments[attachmentIndex], 0, GL_RGBA, GL_UNSIGNED_BYTE, &rgba);
		}
	}
}
