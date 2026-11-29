#include "wfpch.h"
#include "Renderer3D.h"

#include "Waffle/Core/Log.h"
#include "VertexArray.h"
#include "Buffer.h"
#include "Waffle/Renderer/UniformBuffer.h"
#include "Renderer.h"
#include "Renderer2D.h"
#include "Waffle/RHI/GraphicsPipeline.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace Waffle {

	// Batch vertex: geometry baked per-object on the CPU (transform + normal matrix), material
	// parameters carried per-vertex exactly like the 2D quad batcher - no per-draw uniform state,
	// which Vulkan's deferred command buffer cannot express through the shared UBO bindings.
	struct MeshBatchVertex
	{
		glm::vec3 Position;
		glm::vec3 Normal;
		glm::vec4 Tangent;        // xyz = world-space tangent (normal matrix applied), w = UV handedness
		glm::vec2 TexCoord;
		glm::vec4 Color;
		glm::vec2 TilingFactor;
		glm::vec4 TexIndices;     // flat: albedo / normal / ORM / emissive slot; 0 = none (white)
		glm::vec4 PBRParams;      // flat: metallic, roughness, ambient occlusion, normal scale
		glm::vec3 EmissiveColor;  // flat: sRGB color premultiplied by strength (shader linearizes)
		int EntityID;
	};

	struct Renderer3DData
	{
		// Vertex cap bounds a frame's baked geometry; a frame drawing past it flushes mid-batch (NextBatch).
		static const uint32_t MaxVertices = 150000;
		static const uint32_t MaxIndices = MaxVertices * 3;

		Ref<VertexArray> MeshVertexArray;
		Ref<VertexBuffer> MeshVertexBuffer;
		Ref<IndexBuffer> MeshIndexBuffer;
		Ref<Shader> MeshShader;
		Ref<GraphicsPipeline> MeshPipeline;

		uint32_t IndexCount = 0;
		MeshBatchVertex* VertexBufferBase = nullptr;
		MeshBatchVertex* VertexBufferPtr = nullptr;
		uint32_t* IndexBufferBase = nullptr; // per-frame CPU copy; indices are re-offset per object
		uint32_t* IndexBufferPtr = nullptr;

		std::array<Ref<Texture2D>, 32> TextureSlots;
		uint32_t TextureSlotIndex = 1; // 0 = white texture
		Ref<Texture2D> WhiteTexture;

		// FindOrAddTextureSlot's one-entry cache (mirrors Renderer2D).
		Texture2D* LastSlotTexture = nullptr;
		uint32_t LastSlotIndex = 0;

		// Bumped by StartBatch so multi-slot resolution can detect a flush between slots.
		uint64_t BatchGeneration = 0;

		Renderer3D::Statistics Stats;
		Frustum2D ActiveFrustum;

		glm::mat4 ViewProjection;
		glm::vec4 CameraPosition{ 0.0f, 0.0f, 0.0f, 1.0f }; // world space; the shader needs it for specular highlights

		// Camera data goes through the shared binding-0 UBO owned by Renderer2D (see note in Renderer2D.h);
		// only the Lights UBO is 3D-specific.
		Ref<UniformBuffer> LightUniformBuffer;

		struct MeshCommand
		{
			uint32_t IndexOffset = 0;
			uint32_t IndexTotal = 0;
			uint32_t TextureCount = 0;
		};
		std::vector<MeshCommand> Commands;
	};

	static Renderer3DData s_Data;

	void Renderer3D::Init()
	{
		WF_PROFILE_FUNCTION();

		s_Data.MeshVertexArray = VertexArray::Create();
		s_Data.MeshVertexBuffer = VertexBuffer::Create(s_Data.MaxVertices * sizeof(MeshBatchVertex));
		s_Data.MeshVertexBuffer->SetLayout({
			{ ShaderDataType::Float3, "a_Position"		},
			{ ShaderDataType::Float3, "a_Normal"		},
			{ ShaderDataType::Float4, "a_Tangent"		},
			{ ShaderDataType::Float2, "a_TexCoord"		},
			{ ShaderDataType::Float4, "a_Color"			},
			{ ShaderDataType::Float2, "a_TilingFactor"	},
			{ ShaderDataType::Float4, "a_TexIndices"	},
			{ ShaderDataType::Float4, "a_PBRParams"		},
			{ ShaderDataType::Float3, "a_EmissiveColor"	},
			{ ShaderDataType::Int,    "a_EntityID"		}
		});
		s_Data.MeshVertexArray->AddVertexBuffer(s_Data.MeshVertexBuffer);

		s_Data.VertexBufferBase = new MeshBatchVertex[s_Data.MaxVertices];
		s_Data.VertexBufferPtr = s_Data.VertexBufferBase;

		s_Data.IndexBufferBase = new uint32_t[s_Data.MaxIndices];
		s_Data.IndexBufferPtr = s_Data.IndexBufferBase;

		s_Data.WhiteTexture = Texture2D::Create(1, 1);
		uint32_t whiteTextureData = 0xffffffff;
		s_Data.WhiteTexture->SetData(&whiteTextureData, sizeof(uint32_t));
		s_Data.TextureSlots[0] = s_Data.WhiteTexture;

		// Binding 1 = Lights (binding 0 / Camera is the shared 2D/3D buffer, already created by Renderer2D::Init).
		s_Data.LightUniformBuffer = UniformBuffer::Create(sizeof(SceneLightData), 1);
	}

	void Renderer3D::Shutdown()
	{
		delete[] s_Data.VertexBufferBase;
		delete[] s_Data.IndexBufferBase;
		s_Data.VertexBufferBase = nullptr;
		s_Data.VertexBufferPtr = nullptr;
		s_Data.IndexBufferBase = nullptr;
		s_Data.IndexBufferPtr = nullptr;

		// Release GPU objects while the graphics context is alive (see Renderer2D::Shutdown).
		s_Data.MeshVertexArray = nullptr;
		s_Data.MeshVertexBuffer = nullptr;
		s_Data.MeshIndexBuffer = nullptr;
		s_Data.MeshShader = nullptr;
		s_Data.MeshPipeline = nullptr;
		s_Data.WhiteTexture = nullptr;
		s_Data.LightUniformBuffer = nullptr;
		s_Data.Commands.clear();
		for (auto& slot : s_Data.TextureSlots)
			slot = nullptr;
	}

	// Deferred to first BeginScene (Renderer2D::InitShaders pattern) so apps that never render
	// 3D don't touch shader files.
	static void InitShaders()
	{
		if (s_Data.MeshShader)
			return;

		s_Data.MeshShader = ShaderLibrary::Get().Load("assets/shaders/3DMeshShader.glsl");
		WF_CORE_ASSERT(s_Data.MeshShader && s_Data.MeshShader->IsValid(), "Failed to load 3DMeshShader!");

		GraphicsPipeline::Desc pipelineDesc;
		pipelineDesc.Shader     = s_Data.MeshShader;
		pipelineDesc.Blending   = GraphicsPipeline::BlendMode::Opaque;
		pipelineDesc.DepthTest  = true;
		pipelineDesc.DepthWrite = true;
		s_Data.MeshPipeline = GraphicsPipeline::Create(pipelineDesc);
	}

	void Renderer3D::BeginScene(const Camera& camera, const glm::mat4& transform)
	{
		WF_PROFILE_FUNCTION();
		InitShaders();

		s_Data.ViewProjection = camera.GetProjection() * glm::inverse(transform);
		s_Data.CameraPosition = transform[3];
		Renderer::GetCommandBuffer()->UpdateUniformBuffer(Renderer2D::GetCameraUniformBuffer(),
			&s_Data.ViewProjection, sizeof(glm::mat4), 0);
		s_Data.ActiveFrustum = Frustum2D::FromProjectionAndView(camera.GetProjection(), glm::inverse(transform));

		StartBatch();
	}

	void Renderer3D::BeginScene(const EditorCamera& camera)
	{
		WF_PROFILE_FUNCTION();
		InitShaders();

		s_Data.ViewProjection = camera.GetViewProjection();
		s_Data.CameraPosition = glm::vec4(camera.GetPosition(), 1.0f);
		Renderer::GetCommandBuffer()->UpdateUniformBuffer(Renderer2D::GetCameraUniformBuffer(),
			&s_Data.ViewProjection, sizeof(glm::mat4), 0);
		s_Data.ActiveFrustum = Frustum2D::FromProjectionAndView(camera.GetProjection(), camera.GetViewMatrix());

		StartBatch();
	}

	void Renderer3D::SubmitLights(const SceneLightData& lights)
	{
		// One upload per frame: the Vulkan UBO ring gives every SetData its own slice, so the
		// viewer position is merged into the same block instead of being written separately.
		SceneLightData block = lights;
		block.CameraPosition = s_Data.CameraPosition;
		Renderer::GetCommandBuffer()->UpdateUniformBuffer(s_Data.LightUniformBuffer,
			&block, sizeof(SceneLightData), 0);
	}

	void Renderer3D::StartBatch()
	{
		s_Data.IndexCount = 0;
		s_Data.VertexBufferPtr = s_Data.VertexBufferBase;
		s_Data.IndexBufferPtr = s_Data.IndexBufferBase;
		s_Data.TextureSlotIndex = 1;
		s_Data.LastSlotTexture = nullptr; // the pool reset - a cached index would point at nothing
		s_Data.LastSlotIndex = 0;
		s_Data.BatchGeneration++;
		s_Data.Commands.clear();
	}

	// Returns the batch slot serving `texture`, binding it into a free slot when needed
	// (flushing first when full) - mirrors Renderer2D::FindOrAddTextureSlot.
	float Renderer3D::FindOrAddTextureSlot(const Ref<Texture2D>& texture)
	{
		if (texture.get() == s_Data.LastSlotTexture)
			return (float)s_Data.LastSlotIndex;

		for (uint32_t i = 1; i < s_Data.TextureSlotIndex; i++)
		{
			if (*s_Data.TextureSlots[i].get() == *texture.get())
			{
				s_Data.LastSlotTexture = texture.get();
				s_Data.LastSlotIndex = i;
				return (float)i;
			}
		}

		if (s_Data.TextureSlotIndex >= s_Data.TextureSlots.size())
			NextBatch(); // pool full: flush and start fresh, the caller re-resolves its indices

		float index = (float)s_Data.TextureSlotIndex;
		s_Data.TextureSlots[s_Data.TextureSlotIndex] = texture;
		s_Data.TextureSlotIndex++;

		s_Data.LastSlotTexture = texture.get();
		s_Data.LastSlotIndex = (uint32_t)index;
		return index;
	}

	// Normal matrix: normals must be transformed by the inverse transpose of the model matrix
	// so non-uniform scaling keeps them perpendicular to the surface.
	void Renderer3D::DrawMesh(const glm::mat4& transform, const Ref<Mesh>& mesh, const MeshDrawParams& params, int entityID)
	{
		WF_PROFILE_FUNCTION();

		if (!mesh || !mesh->IsValid())
			return;

		// Frustum cull on the transformed local bounds.
		const glm::vec3& boundsMin = mesh->GetBoundsMin();
		const glm::vec3& boundsMax = mesh->GetBoundsMax();
		glm::vec3 worldMin(std::numeric_limits<float>::max()), worldMax(std::numeric_limits<float>::lowest());
		for (int i = 0; i < 8; i++)
		{
			glm::vec3 corner = transform * glm::vec4(
				(i & 1) ? boundsMax.x : boundsMin.x,
				(i & 2) ? boundsMax.y : boundsMin.y,
				(i & 4) ? boundsMax.z : boundsMin.z, 1.0f);
			worldMin = glm::min(worldMin, corner);
			worldMax = glm::max(worldMax, corner);
		}
		if (!IsVisibleInFrustum(worldMin, worldMax))
		{
			s_Data.Stats.CulledMeshCount++;
			return;
		}

		const auto& vertices = mesh->GetVertices();
		const auto& indices = mesh->GetIndices();

		const size_t vertexCount = vertices.size();
		const size_t indexCount = indices.size();

		// A single mesh over the whole batch budget can never fit, even after a flush.
		if (vertexCount > s_Data.MaxVertices)
		{
			WF_CORE_ERROR("Renderer3D: mesh '{0}' has {1} vertices, over the {2}-vertex batch budget - skipping it",
				mesh->GetPath(), vertexCount, s_Data.MaxVertices);
			return;
		}

		if ((uint32_t)(s_Data.VertexBufferPtr - s_Data.VertexBufferBase) + vertexCount > s_Data.MaxVertices)
			NextBatch(); // overflow: flush what we have and start a fresh batch instead of dropping the mesh

		// Resolve the material's texture slots (same atlas scheme as 2D; slot 0 = none/white).
		// A flush can hit mid-resolution when the pool fills - the batch generation detects it
		// and re-resolves all four indices on the fresh batch (a mesh needs at most 4 of 32 slots,
		// so one retry always fits).
		glm::vec4 texIndices(0.0f);
		for (;;)
		{
			const uint64_t generation = s_Data.BatchGeneration;
			texIndices = {
				params.AlbedoTexture   ? FindOrAddTextureSlot(params.AlbedoTexture)   : 0.0f,
				params.NormalTexture   ? FindOrAddTextureSlot(params.NormalTexture)   : 0.0f,
				params.ORMTexture      ? FindOrAddTextureSlot(params.ORMTexture)      : 0.0f,
				params.EmissiveTexture ? FindOrAddTextureSlot(params.EmissiveTexture) : 0.0f,
			};
			if (s_Data.BatchGeneration == generation)
				break;
		}

		const glm::mat3 normalMatrix = glm::inverseTranspose(glm::mat3(transform));

		MeshBatchVertex* batchVertex = s_Data.VertexBufferPtr;
		for (const auto& vertex : vertices)
		{
			batchVertex->Position = transform * glm::vec4(vertex.Position, 1.0f);
			batchVertex->Normal = glm::normalize(normalMatrix * vertex.Normal);

			// Tangents transform like normals; the shader orthonormalizes against the final normal.
			glm::vec3 worldTangent = normalMatrix * glm::vec3(vertex.Tangent);
			float tangentLengthSq = glm::dot(worldTangent, worldTangent);
			worldTangent = (tangentLengthSq > 1e-10f)
				? worldTangent / glm::sqrt(tangentLengthSq)
				: batchVertex->Normal;
			batchVertex->Tangent = glm::vec4(worldTangent, vertex.Tangent.w);

			batchVertex->TexCoord = vertex.TexCoord;
			batchVertex->Color = params.Color;
			batchVertex->TilingFactor = params.TilingFactor;
			batchVertex->TexIndices = texIndices;
			batchVertex->PBRParams = glm::vec4(params.Metallic, params.Roughness, params.AOFactor, params.NormalScale);
			batchVertex->EmissiveColor = params.EmissiveColor * params.EmissiveStrength;
			batchVertex->EntityID = entityID;
			batchVertex++;
		}
		s_Data.VertexBufferPtr = batchVertex;

		// Indices re-offset per object (DrawIndexed has no base-vertex parameter).
		const uint32_t baseVertex = (uint32_t)(s_Data.VertexBufferPtr - s_Data.VertexBufferBase) - (uint32_t)vertexCount;
		for (uint32_t index : indices)
			*s_Data.IndexBufferPtr++ = baseVertex + index;

		s_Data.Commands.push_back({ s_Data.IndexCount, (uint32_t)indexCount, s_Data.TextureSlotIndex });
		s_Data.IndexCount += (uint32_t)indexCount;

		s_Data.Stats.MeshCount++;
		s_Data.Stats.VertexCount += (uint32_t)vertexCount;
	}

	bool Renderer3D::IsVisibleInFrustum(const glm::vec3& min, const glm::vec3& max)
	{
		return s_Data.ActiveFrustum.IsVisible(min, max);
	}

	void Renderer3D::Flush()
	{
		if (s_Data.Commands.empty())
			return;

		uint32_t vertexDataSize = (uint32_t)((uint8_t*)s_Data.VertexBufferPtr - (uint8_t*)s_Data.VertexBufferBase);
		if (vertexDataSize)
			s_Data.MeshVertexBuffer->SetData(s_Data.VertexBufferBase, vertexDataSize);

		uint32_t indexDataSize = (uint32_t)(s_Data.IndexBufferPtr - s_Data.IndexBufferBase) * sizeof(uint32_t);
		if (!s_Data.MeshIndexBuffer)
		{
			// Dynamic (capacity-allocated, ring-sliced on Vulkan): uploaded via SetData every frame.
			s_Data.MeshIndexBuffer = IndexBuffer::Create(s_Data.MaxIndices);
			s_Data.MeshVertexArray->SetIndexBuffer(s_Data.MeshIndexBuffer);
		}
		s_Data.MeshIndexBuffer->SetData(s_Data.IndexBufferBase, indexDataSize);

		CommandBuffer* cmd = Renderer::GetCommandBuffer();

		// The pipeline is identical for every command in the batch - bind it once. Texture counts
		// are monotonic within a batch (slots only accumulate), so one bind covers every
		// consecutive command sharing the same count.
		cmd->BindPipeline(s_Data.MeshPipeline);
		uint32_t boundTextureCount = 0;
		for (const auto& command : s_Data.Commands)
		{
			if (command.IndexTotal == 0)
				continue;

			if (command.TextureCount != boundTextureCount)
			{
				cmd->BindTextures(0, s_Data.TextureSlots.data(), command.TextureCount);
				boundTextureCount = command.TextureCount;
			}
			cmd->DrawIndexed(s_Data.MeshVertexArray, command.IndexTotal, command.IndexOffset);
			s_Data.Stats.DrawCalls++;
		}
	}

	void Renderer3D::NextBatch()
	{
		Flush();
		StartBatch();
	}

	void Renderer3D::EndScene()
	{
		WF_PROFILE_FUNCTION();

		Flush();
		StartBatch();
	}

	void Renderer3D::ResetStats()
	{
		s_Data.Stats = {};
	}

	Renderer3D::Statistics& Renderer3D::GetStats()
	{
		return s_Data.Stats;
	}

}
