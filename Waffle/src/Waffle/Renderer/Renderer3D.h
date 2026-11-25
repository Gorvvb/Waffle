#pragma once

#include "Mesh.h"
#include "Shader.h"
#include "Texture.h"

#include "Waffle/Renderer/Camera.h"
#include "Waffle/Renderer/EditorCamera.h"
#include "Waffle/Renderer/Frustum2D.h"

namespace Waffle {

	// Per-scene light data submitted once per frame by the Scene; mirrors the std140 Lights
	// UBO in 3DMeshShader.glsl. Direction comes from the light entity's rotation applied to
	// (0,0,-1); point/spot lights are positioned by the entity's world translation.
	struct DirectionalLightData
	{
		glm::vec4 DirectionAndIntensity{ 0.0f, -1.0f, 0.0f, 1.0f }; // xyz = normalized direction the light travels, w = intensity
		glm::vec4 ColorAndEnabled{ 1.0f, 1.0f, 1.0f, 0.0f };        // rgb = color, a = ENABLED - must default to 0 (no directional in scene); the gather pass uses a == 0 as its "first directional wins" guard
	};

	struct PointLightData
	{
		glm::vec4 PositionAndRadius{ 0.0f, 0.0f, 0.0f, 10.0f };     // xyz = world position, w = radius
		glm::vec4 ColorAndIntensity{ 1.0f, 1.0f, 1.0f, 1.0f };      // rgb = color, a = intensity
	};

	struct SpotLightData
	{
		glm::vec4 PositionAndRange{ 0.0f, 0.0f, 0.0f, 10.0f };      // xyz = world position, w = range
		glm::vec4 DirectionAndOuterCos{ 0.0f, -1.0f, 0.0f, 0.92f }; // xyz = direction, w = cos(outer cone angle)
		glm::vec4 ColorInnerCosIntensity{ 1.0f, 1.0f, 1.0f, 0.85f };// rgb = color, then inner cos and intensity packed in a
	};

	struct SceneLightData
	{
		DirectionalLightData Directional;
		int PointCount = 0;
		int SpotCount = 0;
		static constexpr uint32_t MaxPointLights = 16;
		static constexpr uint32_t MaxSpotLights = 8;
		PointLightData Points[MaxPointLights];
		SpotLightData Spots[MaxSpotLights];
	};

	// Per-draw material parameters (MeshRendererComponent fields, minus the mesh itself).
	struct MeshDrawParams
	{
		glm::vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		glm::vec2 TilingFactor{ 1.0f, 1.0f };
		float Shininess = 32.0f;
		Ref<Texture2D> Texture = nullptr; // null = plain color
	};

	class Renderer3D
	{
	public:
		static void Init();
		static void Shutdown();

		static void BeginScene(const Camera& camera, const glm::mat4& transform);
		static void BeginScene(const EditorCamera& camera);
		// One update per frame, after BeginScene; read by every mesh drawn this frame.
		static void SubmitLights(const SceneLightData& lights);
		static void DrawMesh(const glm::mat4& transform, const Ref<Mesh>& mesh, const MeshDrawParams& params, int entityID = -1);
		static void EndScene();

		// Z-aware culling over the active camera's frustum (mesh local bounds transformed to world).
		static bool IsVisibleInFrustum(const glm::vec3& min, const glm::vec3& max);

		// Stats
		struct Statistics
		{
			uint32_t DrawCalls = 0;
			uint32_t MeshCount = 0;
			uint32_t VertexCount = 0;
			uint32_t CulledMeshCount = 0;
		};
		static void ResetStats();
		static Statistics& GetStats();

	private:
		static void StartBatch();
	};

}
