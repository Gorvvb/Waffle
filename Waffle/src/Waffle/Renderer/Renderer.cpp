#include "wfpch.h"
#include "Renderer.h"

#include "RendererAPI.h"
#include "Renderer2D.h"
#include "Renderer3D.h"
#include "PostProcessing.h"

namespace Waffle {

	void Renderer::Init()
	{
		// The backend API object must exist before anything queries it (Renderer2D::InitShaders calls GetMaxTextureSlots, first BeginScene records).
		RenderCommand::Init();

		// The command buffer must exist before anything records (Renderer2D pipelines, first BeginScene).
		s_CommandBuffer = CommandBuffer::Create();

		Renderer2D::Init();
		Renderer3D::Init();
	}

	void Renderer::Shutdown()
	{
		// Release GPU objects while the graphics context is still alive.
		Renderer2D::Shutdown();
		Renderer3D::Shutdown();
		PostProcessing::Shutdown();

		Font::ClearCache();
		s_CommandBuffer = nullptr;
	}

	void Renderer::OnWindowResize(uint32_t width, uint32_t height)
	{
		RenderCommand::SetViewPort(0, 0, width, height);
	}

}
