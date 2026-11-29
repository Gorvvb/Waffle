#pragma once

#include "Mesh.h"
#include "Shader.h"
#include "Texture.h"

#include <cstddef>

#include "Waffle/Renderer/Camera.h"
#include "Waffle/Renderer/EditorCamera.h"
#include "Waffle/Renderer/Frustum2D.h"

namespace Waffle {

	// Per-scene light data submitted once per frame by the Scene. The layout is std140 and must
	// mirror the Lights block in 3DMeshShader.glsl: every member is exactly 16 bytes wide, so the
	// C++ and GLSL layouts coincide without depending on GLM's default (4-byte) vector alignment.
	// Colors are linear. Intensity 1.0 gives a white surface that faces the light (at unit
	// distance for point/spot lights) its full brightness.
	struct DirectionalLightData
	{
		glm::vec4 DirectionAndIntensity{ 0.0f, -1.0f, 0.0f, 1.0f }; // xyz = unit direction the light travels, w = intensity
		glm::vec4 ColorAndEnabled{ 1.0f, 1.0f, 1.0f, 0.0f };        // rgb = linear color, a = enabled (0 = the scene has no directional light)
	};

	struct PointLightData
	{
		glm::vec4 PositionAndRange{ 0.0f, 0.0f, 0.0f, 10.0f };      // xyz = world position, w = range (distance where the light has faded to zero)
		glm::vec4 ColorAndIntensity{ 1.0f, 1.0f, 1.0f, 1.0f };      // rgb = linear color, a = intensity
	};

	struct SpotLightData
	{
		glm::vec4 PositionAndRange{ 0.0f, 0.0f, 0.0f, 10.0f };      // xyz = world position, w = range
		glm::vec4 DirectionAndOuterCos{ 0.0f, 0.0f, -1.0f, 0.7f };  // xyz = unit direction the cone points, w = cos(outer cone angle)
		glm::vec4 ColorAndInnerCos{ 1.0f, 1.0f, 1.0f, 0.85f };      // rgb = linear color x intensity, a = cos(inner cone angle)
	};

	struct SceneLightData
	{
		DirectionalLightData Directional;
		glm::vec4 CameraPosition{ 0.0f, 0.0f, 0.0f, 1.0f };        // xyz = world-space viewer position (specular), w unused
		glm::ivec4 LightCounts{ 0, 0, 0, 0 };                      // x = point lights in Points, y = spot lights in Spots
		static constexpr uint32_t MaxPointLights = 16;
		static constexpr uint32_t MaxSpotLights = 8;
		PointLightData Points[MaxPointLights];
		SpotLightData Spots[MaxSpotLights];
	};

	// std140 offsets of the Lights block: catch a layout edit that breaks the shader mirror.
	static_assert(sizeof(SceneLightData) == 960, "SceneLightData must mirror the std140 Lights block in 3DMeshShader.glsl");
	static_assert(offsetof(SceneLightData, CameraPosition) == 32 && offsetof(SceneLightData, LightCounts) == 48, "Lights block header layout changed");
	static_assert(offsetof(SceneLightData, Points) == 64 && offsetof(SceneLightData, Spots) == 576, "Lights block array layout changed");

	// Per-draw material parameters (MeshRendererComponent fields, minus the mesh itself).
	// Metallic/roughness workflow; texture factors multiply the ORM map when present.
	struct MeshDrawParams
	{
		glm::vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };  // albedo multiplier (sRGB)
		glm::vec2 TilingFactor{ 1.0f, 1.0f };

		Ref<Texture2D> AlbedoTexture = nullptr;      // null = plain Color
		Ref<Texture2D> NormalTexture = nullptr;      // null = geometric normal
		Ref<Texture2D> ORMTexture = nullptr;         // null = scalar factors only (R=AO, G=roughness, B=metallic)
		Ref<Texture2D> EmissiveTexture = nullptr;    // null = EmissiveColor alone

		float Metallic = 0.0f;
		float Roughness = 0.5f;
		float AOFactor = 1.0f;
		float NormalScale = 1.0f;

		glm::vec3 EmissiveColor{ 0.0f, 0.0f, 0.0f };
		float EmissiveStrength = 1.0f;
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
		// Returns the batch slot serving `texture`, binding it into a free slot when needed
		// (flushing first when full) - mirrors Renderer2D::FindOrAddTextureSlot.
		static float FindOrAddTextureSlot(const Ref<Texture2D>& texture);
		// Uploads and draws the current batch (no-op when nothing was baked).
		static void Flush();
		// Flush + fresh batch - called when a mesh would overflow the vertex or texture budget,
		// so oversized frames split into multiple passes instead of dropping geometry.
		static void NextBatch();
	};

}
