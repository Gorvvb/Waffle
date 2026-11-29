#include "wfpch.h"
#include "Mesh.h"

#include "Texture.h" // ResolveTexturePath - assets resolve like textures

#include "Waffle/Core/Log.h"

#include <tiny_obj_loader.h>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

#include <fstream>

namespace Waffle {

	// OBJ v coordinate points up while engine textures sample top-left down; flipping once at
	// import makes image textures land upright on meshes, matching the quad pipeline.
	static glm::vec2 FlipObjUV(const glm::vec2& uv)
	{
		return { uv.x, 1.0f - uv.y };
	}

	// Smooth normals from triangle geometry: accumulate per-vertex face normals, then normalize.
	static void ComputeSmoothNormals(std::vector<Mesh::Vertex>& vertices, const std::vector<uint32_t>& indices)
	{
		for (auto& vertex : vertices)
			vertex.Normal = glm::vec3(0.0f);

		for (size_t i = 0; i + 2 < indices.size(); i += 3)
		{
			Mesh::Vertex& a = vertices[indices[i + 0]];
			Mesh::Vertex& b = vertices[indices[i + 1]];
			Mesh::Vertex& c = vertices[indices[i + 2]];
			glm::vec3 faceNormal = glm::cross(b.Position - a.Position, c.Position - a.Position);
			a.Normal += faceNormal;
			b.Normal += faceNormal;
			c.Normal += faceNormal;
		}

		for (auto& vertex : vertices)
		{
			float lengthSq = glm::dot(vertex.Normal, vertex.Normal);
			vertex.Normal = (lengthSq > 0.0f) ? vertex.Normal / glm::sqrt(lengthSq) : glm::vec3(0.0f, 1.0f, 0.0f);
		}
	}

	// Tangent space per Lengyel ("Computing Tangent Space for Basic Meshes"): accumulate the
	// tangent that maps world-space to +U per triangle, orthonormalize against the normal, and
	// derive the bitangent handedness from the UV mapping (sign of cross(N, T) vs the UV-derived
	// bitangent). Degenerate UV triangles are skipped; vertices without a usable tangent fall
	// back to any vector orthogonal to the normal so the frame stays valid.
	static void ComputeTangents(std::vector<Mesh::Vertex>& vertices, const std::vector<uint32_t>& indices)
	{
		std::vector<glm::vec3> tangents(vertices.size(), glm::vec3(0.0f));
		std::vector<float> handedness(vertices.size(), 0.0f);

		for (size_t i = 0; i + 2 < indices.size(); i += 3)
		{
			Mesh::Vertex& a = vertices[indices[i + 0]];
			Mesh::Vertex& b = vertices[indices[i + 1]];
			Mesh::Vertex& c = vertices[indices[i + 2]];

			glm::vec3 edge1 = b.Position - a.Position;
			glm::vec3 edge2 = c.Position - a.Position;
			glm::vec2 duv1 = b.TexCoord - a.TexCoord;
			glm::vec2 duv2 = c.TexCoord - a.TexCoord;

			float determinant = duv1.x * duv2.y - duv2.x * duv1.y;
			if (glm::abs(determinant) < 1e-10f)
				continue; // zero-area UV triangle - no meaningful frame

			// Tangent (+U direction) and bitangent (+V direction) from the position/UV derivatives.
			glm::vec3 tangent = glm::vec3(edge1 * duv2.y - edge2 * duv1.y) / determinant;
			glm::vec3 uvBitangent = glm::vec3(edge2 * duv1.x - edge1 * duv2.x) / determinant;
			tangents[indices[i + 0]] += tangent;
			tangents[indices[i + 1]] += tangent;
			tangents[indices[i + 2]] += tangent;

			for (int corner = 0; corner < 3; corner++)
			{
				uint32_t index = indices[i + corner];
				const Mesh::Vertex& vertex = vertices[index];
				glm::vec3 geometricBitangent = glm::cross(vertex.Normal, tangent);
				handedness[index] += glm::dot(geometricBitangent, uvBitangent) >= 0.0f ? 1.0f : -1.0f;
			}
		}

		for (size_t i = 0; i < vertices.size(); i++)
		{
			Mesh::Vertex& vertex = vertices[i];
			glm::vec3 normal = vertex.Normal;
			glm::vec3 t = tangents[i];

			// Gram-Schmidt: make the tangent perpendicular to the normal.
			t -= normal * glm::dot(normal, t);
			float lengthSq = glm::dot(t, t);
			if (lengthSq > 1e-10f)
			{
				t /= glm::sqrt(lengthSq);
			}
			else
			{
				// Degenerate UVs: any vector orthogonal to the normal keeps the frame usable.
				t = glm::abs(normal.y) < 0.99f
					? glm::cross(normal, glm::vec3(0, 1, 0))
					: glm::cross(normal, glm::vec3(1, 0, 0));
			}

			float w = (handedness[i] < 0.0f) ? -1.0f : 1.0f;
			vertex.Tangent = glm::vec4(t, w);
		}
	}

	Ref<Mesh> Mesh::Create(const std::string& path)
	{
		Ref<Mesh> mesh = Ref<Mesh>(new Mesh());
		mesh->m_Path = path;

		std::filesystem::path fullPath = ResolveTexturePath(path); // OBJs resolve like any other asset under the project's Assets/ dir

		tinyobj::ObjReaderConfig config;
		config.triangulate = true;
		config.mtl_search_path = ""; // materials come from MeshRendererComponent; .mtl files are ignored

		tinyobj::ObjReader reader;
		if (!reader.ParseFromFile(fullPath.string(), config))
		{
			if (!reader.Error().empty())
				WF_CORE_ERROR("Mesh: failed to load '{0}': {1}", path, reader.Error());
			else
				WF_CORE_ERROR("Mesh: failed to load '{0}'", path);
			return mesh;
		}

		if (!reader.Warning().empty())
			WF_CORE_WARN("Mesh: '{0}': {1}", path, reader.Warning());

		const tinyobj::attrib_t& attrib = reader.GetAttrib();
		const std::vector<tinyobj::shape_t>& shapes = reader.GetShapes();

		const bool hasNormals = !attrib.normals.empty();
		const bool hasUVs = !attrib.texcoords.empty();

		size_t vertexCount = 0;
		for (const auto& shape : shapes)
			vertexCount += shape.mesh.indices.size();

		if (vertexCount == 0)
		{
			WF_CORE_WARN("Mesh: '{0}' contains no triangles", path);
			return mesh;
		}

		mesh->m_Vertices.reserve(vertexCount);
		mesh->m_Indices.reserve(vertexCount);

		for (const auto& shape : shapes)
		{
			for (const auto& index : shape.mesh.indices)
			{
				Mesh::Vertex vertex;
				vertex.Position = {
					attrib.vertices[3 * size_t(index.vertex_index) + 0],
					attrib.vertices[3 * size_t(index.vertex_index) + 1],
					attrib.vertices[3 * size_t(index.vertex_index) + 2] };

				if (hasNormals && index.normal_index >= 0)
				{
					vertex.Normal = {
						attrib.normals[3 * size_t(index.normal_index) + 0],
						attrib.normals[3 * size_t(index.normal_index) + 1],
						attrib.normals[3 * size_t(index.normal_index) + 2] };
				}

				if (hasUVs && index.texcoord_index >= 0)
				{
					vertex.TexCoord = FlipObjUV({
						attrib.texcoords[2 * size_t(index.texcoord_index) + 0],
						attrib.texcoords[2 * size_t(index.texcoord_index) + 1] });
				}

				mesh->m_Indices.push_back((uint32_t)mesh->m_Vertices.size());
				mesh->m_Vertices.push_back(vertex);
			}
		}

		if (!hasNormals)
			ComputeSmoothNormals(mesh->m_Vertices, mesh->m_Indices);

		ComputeTangents(mesh->m_Vertices, mesh->m_Indices);

		mesh->RecomputeBounds();

		WF_CORE_TRACE("Mesh: loaded '{0}' ({1} vertices, {2} triangles{3})",
			path, mesh->m_Vertices.size(), mesh->m_Indices.size() / 3, hasNormals ? "" : ", computed normals");
		return mesh;
	}

	void Mesh::RecomputeBounds()
	{
		m_BoundsMin = glm::vec3(std::numeric_limits<float>::max());
		m_BoundsMax = glm::vec3(std::numeric_limits<float>::lowest());
		for (const auto& vertex : m_Vertices)
		{
			m_BoundsMin = glm::min(m_BoundsMin, vertex.Position);
			m_BoundsMax = glm::max(m_BoundsMax, vertex.Position);
		}
	}

	// --- Procedural primitives -----------------------------------------------------------

	namespace
	{
		// All primitives are CCW-outward triangulated, centered on the origin, radius/extent 0.5.
		void BuildCube(std::vector<Mesh::Vertex>& vertices, std::vector<uint32_t>& indices)
		{
			constexpr float h = 0.5f;
			const glm::vec3 normals[6] = {
				{ 0, 0, -1 }, { 0, 0, 1 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }
			};
			const glm::vec3 uAxes[6] = {
				{ -1, 0, 0 }, { 1, 0, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 1, 0, 0 }, { 1, 0, 0 }
			};
			const glm::vec3 vAxes[6] = {
				{ 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }
			};

			for (int face = 0; face < 6; face++)
			{
				const glm::vec3 n = normals[face];
				const glm::vec3 u = uAxes[face];
				const glm::vec3 v = vAxes[face];
				const glm::vec2 uvs[4] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
				const int corners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };

				uint32_t base = (uint32_t)vertices.size();
				for (int c = 0; c < 4; c++)
				{
					glm::vec3 position = n * h
						+ u * (float)corners[c][0] * h
						+ v * (float)corners[c][1] * h;
					vertices.push_back({ position, n, uvs[c] });
				}
				indices.insert(indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
			}
		}

		// One latitude ring of a sphere (or hemisphere slice) at elevation angle.
		void AddSphereRing(std::vector<Mesh::Vertex>& vertices, float radius, float centerY, float elevationRad, int segments, float vCoord)
		{
			float cosE = glm::cos(elevationRad);
			float sinE = glm::sin(elevationRad);
			for (int s = 0; s <= segments; s++)
			{
				float phi = glm::two_pi<float>() * (float)s / (float)segments;
				glm::vec3 n(cosE * glm::sin(phi), sinE, cosE * glm::cos(phi));
				vertices.push_back({ n * radius + glm::vec3(0, centerY, 0), n, { (float)s / (float)segments, vCoord } });
			}
		}

		void BuildSphere(std::vector<Mesh::Vertex>& vertices, std::vector<uint32_t>& indices, float radius, int rings, int segments, float centerY)
		{
			// Ring rows from top pole (+90) to bottom pole (-90); consecutive rows stitch into quads.
			std::vector<uint32_t> rowStarts;
			for (int r = 0; r <= rings; r++)
			{
				float elevation = glm::half_pi<float>() - glm::pi<float>() * (float)r / (float)rings;
				rowStarts.push_back((uint32_t)vertices.size());
				AddSphereRing(vertices, radius, centerY, elevation, segments, (float)r / (float)rings);
			}

			for (int r = 0; r < rings; r++)
			{
				for (int s = 0; s < segments; s++)
				{
					uint32_t a = rowStarts[r] + s, b = rowStarts[r] + s + 1;
					uint32_t c = rowStarts[r + 1] + s, d = rowStarts[r + 1] + s + 1;
					indices.insert(indices.end(), { a, d, c, a, b, d });
				}
			}
		}

		void BuildCylinderCap(std::vector<Mesh::Vertex>& vertices, std::vector<uint32_t>& indices, float radius, float y, bool top, int segments)
		{
			glm::vec3 normal(0.0f, top ? 1.0f : -1.0f, 0.0f);
			glm::vec2 centerUV(0.5f, 0.5f);
			uint32_t center = (uint32_t)vertices.size();
			vertices.push_back({ { 0, y, 0 }, normal, centerUV });

			uint32_t rimStart = (uint32_t)vertices.size();
			for (int s = 0; s <= segments; s++)
			{
				float phi = glm::two_pi<float>() * (float)s / (float)segments;
				glm::vec3 p(glm::sin(phi) * radius, y, glm::cos(phi) * radius);
				vertices.push_back({ p, normal, { glm::sin(phi) * 0.5f + 0.5f, glm::cos(phi) * 0.5f + 0.5f } });
			}

			for (int s = 0; s < segments; s++)
			{
				uint32_t a = rimStart + s, b = rimStart + s + 1;
				if (top) indices.insert(indices.end(), { center, b, a });
				else     indices.insert(indices.end(), { center, a, b });
			}
		}

		void BuildCylinder(std::vector<Mesh::Vertex>& vertices, std::vector<uint32_t>& indices, float radius, float halfHeight, int segments, bool withCaps)
		{
			// Side: two rings stitched into quads; normals are radial.
			uint32_t topStart = (uint32_t)vertices.size();
			uint32_t bottomStart = topStart + (segments + 1);
			for (int s = 0; s <= segments; s++)
			{
				float phi = glm::two_pi<float>() * (float)s / (float)segments;
				glm::vec3 n(glm::sin(phi), 0.0f, glm::cos(phi));
				glm::vec2 uv((float)s / (float)segments, 1.0f);
				vertices.push_back({ n * radius + glm::vec3(0, halfHeight, 0), n, uv });
				uv.y = 0.0f;
				vertices.push_back({ n * radius - glm::vec3(0, halfHeight, 0), n, uv });
			}
			for (int s = 0; s < segments; s++)
			{
				uint32_t t0 = topStart + s, t1 = topStart + s + 1;
				uint32_t b0 = bottomStart + s, b1 = bottomStart + s + 1;
				indices.insert(indices.end(), { t0, t1, b1, t0, b1, b0 });
			}

			if (withCaps)
			{
				BuildCylinderCap(vertices, indices, radius, halfHeight, true, segments);
				BuildCylinderCap(vertices, indices, radius, -halfHeight, false, segments);
			}
		}

		void BuildPlane(std::vector<Mesh::Vertex>& vertices, std::vector<uint32_t>& indices)
		{
			constexpr float h = 0.5f;
			glm::vec3 normal(0, 1, 0);
			uint32_t base = (uint32_t)vertices.size();
			vertices.push_back({ { -h, 0, -h }, normal, { 0, 0 } });
			vertices.push_back({ {  h, 0, -h }, normal, { 1, 0 } });
			vertices.push_back({ {  h, 0,  h }, normal, { 1, 1 } });
			vertices.push_back({ { -h, 0,  h }, normal, { 0, 1 } });
			indices.insert(indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
		}
	}

	Ref<Mesh> Mesh::CreatePrimitive(Primitive type)
	{
		Ref<Mesh> mesh = Ref<Mesh>(new Mesh());
		switch (type)
		{
		case Primitive::Cube:
			BuildCube(mesh->m_Vertices, mesh->m_Indices);
			mesh->m_Path = "Primitive:Cube";
			break;
		case Primitive::Sphere:
			BuildSphere(mesh->m_Vertices, mesh->m_Indices, 0.5f, 16, 24, 0.0f);
			mesh->m_Path = "Primitive:Sphere";
			break;
		case Primitive::Cylinder:
			BuildCylinder(mesh->m_Vertices, mesh->m_Indices, 0.5f, 0.5f, 24, true);
			mesh->m_Path = "Primitive:Cylinder";
			break;
		case Primitive::Capsule:
			// Hemisphere tops/bottoms + a straight band; total height = 1.0.
			BuildCylinder(mesh->m_Vertices, mesh->m_Indices, 0.25f, 0.25f, 24, false);
			BuildSphere(mesh->m_Vertices, mesh->m_Indices, 0.25f, 8, 24, 0.25f);
			BuildSphere(mesh->m_Vertices, mesh->m_Indices, 0.25f, 8, 24, -0.25f);
			mesh->m_Path = "Primitive:Capsule";
			break;
		case Primitive::Plane:
			BuildPlane(mesh->m_Vertices, mesh->m_Indices);
			mesh->m_Path = "Primitive:Plane";
			break;
		}

		ComputeTangents(mesh->m_Vertices, mesh->m_Indices);

		mesh->RecomputeBounds();
		return mesh;
	}

	bool Mesh::SaveObj(const std::filesystem::path& path) const
	{
		if (m_Vertices.empty())
			return false;

		std::ofstream out(path);
		if (!out)
		{
			WF_CORE_ERROR("Mesh: failed to write '{0}'", path.string());
			return false;
		}

		out << "# Generated by Waffle\n";
		for (const auto& vertex : m_Vertices)
		{
			out << "v " << vertex.Position.x << ' ' << vertex.Position.y << ' ' << vertex.Position.z << '\n';
			out << "vt " << vertex.TexCoord.x << ' ' << vertex.TexCoord.y << '\n';
			out << "vn " << vertex.Normal.x << ' ' << vertex.Normal.y << ' ' << vertex.Normal.z << '\n';
		}
		for (size_t i = 0; i + 2 < m_Indices.size(); i += 3)
		{
			uint32_t a = m_Indices[i + 0] + 1, b = m_Indices[i + 1] + 1, c = m_Indices[i + 2] + 1;
			out << "f " << a << '/' << a << '/' << a << ' ' << b << '/' << b << '/' << b << ' ' << c << '/' << c << '/' << c << '\n';
		}
		return true;
	}

}
