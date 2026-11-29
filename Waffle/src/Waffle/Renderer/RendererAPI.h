#pragma once

#include <glm/glm.hpp>

#include "VertexArray.h"

namespace Waffle {
	
	class RendererAPI
	{
	public:
		enum class API
		{
			None = 0,
			OpenGL = 1,
			Vulkan = 2
		};
	public:
		virtual ~RendererAPI() = default;

		virtual void Init() = 0;
		virtual void SetViewPort(uint32_t x, uint32_t y, uint32_t width, uint32_t height) = 0;

		virtual void SetClearColor(const glm::vec4& color) = 0;
		virtual void Clear() = 0;

		virtual uint32_t GetMaxTextureSlots() const = 0;

		// Largest MSAA sample count the device supports for framebuffers with our attachment mix (color + integer + depth), as a power of two in [1, 8].
		virtual uint32_t GetMaxSampleCount() const = 0;

		inline static API GetAPI() { return s_API; }
		// Must be called BEFORE Renderer::Init (backend is chosen once per process).
		static void SetAPI(API api);
	private:
		static API s_API;
	};
}