#pragma once

#include "Waffle/Core/Base.h"

#include <cstdint>
#include <vector>

namespace Waffle {

	enum class FramebufferTextureFormat
	{
		None = 0,

		// Color
		RGBA8,
		RGBA16F,
		RED_INTEGER,

		// Depth / stencil
		DEPTH24STENCIL8,

		// Defaults
		Depth = DEPTH24STENCIL8
	};

	struct FramebufferTextureSpecification
	{
		FramebufferTextureSpecification() = default;
		FramebufferTextureSpecification(FramebufferTextureFormat format)
			: TextureFormat(format) {}

		FramebufferTextureFormat TextureFormat = FramebufferTextureFormat::None;

		// TODO: Filtering and wrapping
	};

	struct FramebufferAttachmentSpecification
	{
		FramebufferAttachmentSpecification() = default;
		FramebufferAttachmentSpecification(std::initializer_list<FramebufferTextureSpecification> attachments)
			: Attachments(attachments) {}

		std::vector<FramebufferTextureSpecification> Attachments;
	};

	struct FramebufferSpecification
	{
		uint32_t Width = 0, Height = 0;
		// MSAA sample count for the render target (1 = off). Depth is never resolved; consumers always see resolved color data.
		uint32_t Samples = 1;
		FramebufferAttachmentSpecification Attachments;
		bool SwapChainTarget = false;
	};

#include "Waffle/Core/Ref.h"

	class Framebuffer : public RefCounted
	{
	public:
		virtual ~Framebuffer() = default;
		virtual void Bind() = 0;
		virtual void Unbind() = 0;

		virtual void Resize(uint32_t width, uint32_t height) = 0;
		// Changes the MSAA sample count and recreates all attachments. Clamped internally to the device maximum; 1 = off.
		virtual void SetSampleCount(uint32_t samples) = 0;
		virtual uint32_t GetSampleCount() const = 0;
		virtual bool IsMultisampled() const = 0;

		virtual int ReadPixel(uint32_t attachmentIndex, int x, int y) = 0;

		// Debug/analysis helper: reads a full color attachment back as RGBA8, row 0 = top of the image.
		// Returns the resolved attachment when the target is multisampled. Returns an empty buffer when
		// the backend has no full-frame readback (Vulkan) or the index is invalid.
		virtual std::vector<uint8_t> ReadAttachmentRGBA8(uint32_t attachmentIndex = 0)
		{
			return {};
		}

		virtual void ClearAttachment(uint32_t attachmentIndex, int value) = 0;

		// Explicit bridge for displaying a color attachment through ImGui (viewport images, panel previews); backend-specific payload - see Texture::GetImGuiTextureId. Not a storable ID.
		// On a multisampled framebuffer this exposes the resolved single-sample data, never the raw MSAA attachment.
		virtual void* GetImGuiAttachmentId(uint32_t index = 0) const = 0;

		virtual const FramebufferSpecification& GetSpecification() const = 0;

		static Ref<Framebuffer> Create(const FramebufferSpecification& spec);
	};
}