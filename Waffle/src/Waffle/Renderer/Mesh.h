#pragma once

#include "Waffle/Core/Base.h"
#include "Waffle/Core/Ref.h"

#include <glm/glm.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace Waffle {

	// CPU-side static mesh asset loaded from an OBJ file (tinyobjloader) or generated
	// procedurally (CreatePrimitive). Geometry only - material parameters live on
	// MeshRendererComponent, mirroring how SpriteRendererComponent owns color/tiling while
	// Texture2D is pure pixels. Normals are computed (smooth, area weighted) when an OBJ file
	// does not provide them; UVs are taken as-is when present.
	class Mesh : public RefCounted
	{
	public:
		// Procedural primitives the editor can stamp into a project (written to disk as OBJ).
		enum class Primitive { Cube, Sphere, Cylinder, Capsule, Plane };

		// Interleaved source vertex (the batcher transforms and copies these per draw).
		// Tangent (last, defaulted) keeps the primitives' positional aggregate initializers valid:
		// xyz = unit tangent pointing along +U in UV space (Gram-Schmidt against the normal),
		// w = UV handedness (+1/-1) for reconstructing the bitangent. Computed at load for every
		// mesh (OBJ and primitives) so normal maps have a tangent frame.
		struct Vertex
		{
			glm::vec3 Position;
			glm::vec3 Normal;
			glm::vec2 TexCoord;
			glm::vec4 Tangent{ 0.0f, 0.0f, 0.0f, 1.0f };
		};

		// Loads an OBJ relative to the project's asset directory (same resolution rules as textures).
		static Ref<Mesh> Create(const std::string& path);

		// Generates a unit primitive centered on the origin (radius/extent 0.5, so default
		// collider half-sizes match the visible surface).
		static Ref<Mesh> CreatePrimitive(Primitive type);

		// Writes the mesh as a plain OBJ (v/vt/vn + triangulated faces). Used by the editor to
		// materialize generated primitives as regular asset files.
		bool SaveObj(const std::filesystem::path& path) const;

		const std::vector<Vertex>& GetVertices() const { return m_Vertices; }
		const std::vector<uint32_t>& GetIndices() const { return m_Indices; }
		const std::string& GetPath() const { return m_Path; }

		// Local-space bounds (used for frustum culling and collider fitting).
		const glm::vec3& GetBoundsMin() const { return m_BoundsMin; }
		const glm::vec3& GetBoundsMax() const { return m_BoundsMax; }

		bool IsValid() const { return !m_Indices.empty(); }

		Mesh() = default;

	private:
		std::vector<Vertex> m_Vertices;
		std::vector<uint32_t> m_Indices;
		std::string m_Path;
		glm::vec3 m_BoundsMin{ 0.0f };
		glm::vec3 m_BoundsMax{ 0.0f };

		void RecomputeBounds();
	};

}
