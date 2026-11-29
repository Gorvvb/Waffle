#include "wfpch.h"
#include "SceneSerializer.h"
#include "Waffle/Scripting/CSharpScriptEngine.h"
#include "Waffle/Core/VFS.h"

#include "Entity.h"
#include "Components.h"

#include <fstream>

#include <yaml-cpp/yaml.h>

namespace YAML {

	template<>
	struct convert<glm::vec2>
	{
		static Node encode(const glm::vec2& rhs)
		{
			Node node;
			node.push_back(rhs.x);
			node.push_back(rhs.y);
			node.SetStyle(EmitterStyle::Flow);
			return node;
		}

		static bool decode(const Node& node, glm::vec2& rhs)
		{
			if (!node.IsSequence() || node.size() != 2)
			{
				if (node.IsScalar())
				{
					float val = node.as<float>();
					rhs = glm::vec2(val);
					return true;
				}
				return false;
			}

			rhs.x = node[0].as<float>();
			rhs.y = node[1].as<float>();
			return true;
		}
	};

	template<>
	struct convert<glm::vec3>
	{
		static Node encode(const glm::vec3& rhs)
		{
			Node node;
			node.push_back(rhs.x);
			node.push_back(rhs.y);
			node.push_back(rhs.z);
			node.SetStyle(EmitterStyle::Flow);
			return node;
		}

		static bool decode(const Node& node, glm::vec3& rhs)
		{
			if (!node.IsSequence() || node.size() != 3)
				return false;
			rhs.x = node[0].as<float>();
			rhs.y = node[1].as<float>();
			rhs.z = node[2].as<float>();
			return true;
		}
	};

	template<>
	struct convert<glm::vec4>
	{
		static Node encode(const glm::vec4& rhs)
		{
			Node node;
			node.push_back(rhs.x);
			node.push_back(rhs.y);
			node.push_back(rhs.z);
			node.push_back(rhs.w);
			node.SetStyle(EmitterStyle::Flow);
			return node;
		}

		static bool decode(const Node& node, glm::vec4& rhs)
		{
			if (!node.IsSequence() || node.size() != 4)
				return false;
			rhs.x = node[0].as<float>();
			rhs.y = node[1].as<float>();
			rhs.z = node[2].as<float>();
			rhs.w = node[3].as<float>();
			return true;
		}
	};
	template<>
	struct convert<glm::uvec2>
	{
		static Node encode(const glm::uvec2& rhs)
		{
			Node node;
			node.push_back(rhs.x);
			node.push_back(rhs.y);
			node.SetStyle(EmitterStyle::Flow);
			return node;
		}

		static bool decode(const Node& node, glm::uvec2& rhs)
		{
			if (!node.IsSequence() || node.size() != 2)
				return false;
			rhs.x = node[0].as<uint32_t>();
			rhs.y = node[1].as<uint32_t>();
			return true;
		}
	};
}

// Bump when the scene/prefab format changes; readers fall back to 1 when the field is absent (pre-versioning files).
	constexpr int WF_SCENE_FORMAT_VERSION = 3;

namespace Waffle {

	YAML::Emitter& operator<<(YAML::Emitter& out, const glm::uvec2& v)
	{
		out << YAML::Flow;
		out << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
		return out;
	}

	YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec2& v)
	{
		out << YAML::Flow;
		out << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
		return out;
	}

	YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec3& v)
	{
		out << YAML::Flow;
		out << YAML::BeginSeq << v.x << v.y << v.z << YAML::EndSeq;
		return out;
	}

	YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec4& v)
	{
		out << YAML::Flow;
		out << YAML::BeginSeq << v.x << v.y << v.z << v.w << YAML::EndSeq;
		return out;
	}

	static std::string Rigidbody2DBodyTypeToString(Rigidbody2DComponent::BodyType bodyType)
	{
		switch (bodyType)
		{
			case Rigidbody2DComponent::BodyType::Static:	return "Static";
			case Rigidbody2DComponent::BodyType::Dynamic:	return "Dynamic";
			case Rigidbody2DComponent::BodyType::Kinematic: return "Kinematic";
		}

		WF_CORE_ASSERT(false, "Unknown body type!");
		return {};
	}

	static Rigidbody2DComponent::BodyType Rigidbody2DBodyTypeFromString(const std::string& bodyTypeString)
	{
		if (bodyTypeString == "Static") return Rigidbody2DComponent::BodyType::Static;
		if (bodyTypeString == "Dynamic") return Rigidbody2DComponent::BodyType::Dynamic;
		if (bodyTypeString == "Kinematic") return Rigidbody2DComponent::BodyType::Kinematic;

		WF_CORE_ASSERT(false, "Unknown body type!");
		return Rigidbody2DComponent::BodyType::Static;
	}

	static std::string Rigidbody3DBodyTypeToString(Rigidbody3DComponent::BodyType bodyType)
	{
		switch (bodyType)
		{
			case Rigidbody3DComponent::BodyType::Static:	return "Static";
			case Rigidbody3DComponent::BodyType::Dynamic:	return "Dynamic";
			case Rigidbody3DComponent::BodyType::Kinematic: return "Kinematic";
		}

		WF_CORE_ASSERT(false, "Unknown body type!");
		return {};
	}

	static Rigidbody3DComponent::BodyType Rigidbody3DFromString(const std::string& bodyTypeString)
	{
		if (bodyTypeString == "Static") return Rigidbody3DComponent::BodyType::Static;
		if (bodyTypeString == "Dynamic") return Rigidbody3DComponent::BodyType::Dynamic;
		if (bodyTypeString == "Kinematic") return Rigidbody3DComponent::BodyType::Kinematic;

		WF_CORE_ASSERT(false, "Unknown body type!");
		return Rigidbody3DComponent::BodyType::Static;
	}

	SceneSerializer::SceneSerializer(const Ref<Scene>& scene)
		: m_Scene(scene)
	{

	}

	// Shared by the scene and prefab loaders - per-camera post-processing.
	static void DeserializePostProcessing(const YAML::Node& node, PostProcessingSettings& pp)
	{
		if (node["EnablePostProcessing"]) pp.EnablePostProcessing = node["EnablePostProcessing"].as<bool>(false);
		if (node["EnableBloom"])          pp.EnableBloom = node["EnableBloom"].as<bool>(false);
		if (node["BloomThreshold"])       pp.BloomThreshold = node["BloomThreshold"].as<float>(0.8f);
		if (node["BloomIntensity"])       pp.BloomIntensity = node["BloomIntensity"].as<float>(1.0f);
		if (node["BloomColor"])           pp.BloomColor = node["BloomColor"].as<glm::vec3>();
		if (node["EnableVignette"])       pp.EnableVignette = node["EnableVignette"].as<bool>(false);
		if (node["VignetteIntensity"])    pp.VignetteIntensity = node["VignetteIntensity"].as<float>(0.4f);
		if (node["VignetteSmoothness"])   pp.VignetteSmoothness = node["VignetteSmoothness"].as<float>(0.6f);
		if (node["VignetteColor"])        pp.VignetteColor = node["VignetteColor"].as<glm::vec3>();
		if (node["EnableTonemapping"])    pp.EnableTonemapping = node["EnableTonemapping"].as<bool>(false);
		if (node["Exposure"])             pp.Exposure = node["Exposure"].as<float>(1.0f);
		if (node["Contrast"])             pp.Contrast = node["Contrast"].as<float>(1.0f);
		if (node["Saturation"])           pp.Saturation = node["Saturation"].as<float>(1.0f);
		if (node["ColorGradingTint"])     pp.ColorGradingTint = node["ColorGradingTint"].as<glm::vec3>();
	}

	struct ScriptScanCache
	{
		std::unordered_map<std::string, std::filesystem::path> Paths;
		bool Done = false;
	};

	// Fallback for script paths that moved: scan Assets recursively for .cs files by filename.
	static std::filesystem::path FindScriptAnywhere(ScriptScanCache& cache, const std::string& scriptName)
	{
		if (!cache.Done)
		{
			cache.Done = true;
			std::error_code ec;
			for (auto& entry : std::filesystem::recursive_directory_iterator("Assets", ec))
			{
				if (entry.is_regular_file(ec))
				{
					std::string fn = entry.path().filename().string();
					if (fn.size() >= 3 && fn.compare(fn.size() - 3, 3, ".cs") == 0)
						cache.Paths[fn] = entry.path();
				}
			}
		}
		auto it = cache.Paths.find(scriptName);
		return (it != cache.Paths.end()) ? it->second : std::filesystem::path();
	}

	static void DeserializeEntityComponents(Scene* scene, Entity& deserializedEntity,
		const YAML::Node& entityNode, bool isPrefab, ScriptScanCache& scanCache);

	// Thin wrapper kept for the two prefab call sites: prefab instances pass isPrefab=true.

	static void DeserializePrefabComponents(Scene* scene, Entity& deserializedEntity, const YAML::Node& entityNode)
	{
		ScriptScanCache scanCache;
		DeserializeEntityComponents(scene, deserializedEntity, entityNode, true, scanCache);
	}

	static void SerializeEntity(YAML::Emitter& out, Entity entity)
	{
		WF_CORE_ASSERT(entity.HasComponent<IDComponent>());
		out << YAML::BeginMap; // Entity
		out << YAML::Key << "Entity" << YAML::Value << entity.GetUUID();

		if (entity.HasComponent<TagComponent>())
		{
			out << YAML::Key << "TagComponent";
			out << YAML::BeginMap; // TagComponent

			auto& tag = entity.GetComponent<TagComponent>().Tag;
			out << YAML::Key << "Tag" << YAML::Value << tag;

			out << YAML::EndMap; // TagComponent

			// Hidden (SetActive / hierarchy dot) entities stay hidden in editor, runtime, exported games.
			if (entity.HasComponent<DisabledComponent>())
				out << YAML::Key << "Disabled" << YAML::Value << true;
		}

		if (entity.HasComponent<TransformComponent>())
		{
			out << YAML::Key << "TransformComponent";
			out << YAML::BeginMap; // TransformComponent

			auto& tc = entity.GetComponent<TransformComponent>();
			out << YAML::Key << "Translation" << YAML::Value << tc.Translation;
			out << YAML::Key << "Rotation" << YAML::Value << tc.Rotation;
			out << YAML::Key << "Scale" << YAML::Value << tc.Scale;

			out << YAML::EndMap; // TransformComponent
		}

		if (entity.HasComponent<CameraComponent>())
		{
			out << YAML::Key << "CameraComponent";
			out << YAML::BeginMap; // CameraComponent

			auto& cameraComponent = entity.GetComponent<CameraComponent>();
			auto& camera = cameraComponent.Camera;

			out << YAML::Key << "Camera" << YAML::Value;
			out << YAML::BeginMap; // Camera
			out << YAML::Key << "ProjectionType" << YAML::Value << (int)camera.GetProjectionType();
			out << YAML::Key << "PerspectiveFov" << YAML::Value << camera.GetPerspectiveVerticalFOV();
			out << YAML::Key << "PerspectiveNear" << YAML::Value << camera.GetPerspectiveNearClip();
			out << YAML::Key << "PerspectiveFar" << YAML::Value << camera.GetPerspectiveFarClip();
			out << YAML::Key << "OrthographicSize" << YAML::Value << camera.GetOrthographicSize();
			out << YAML::Key << "OrthographicNear" << YAML::Value << camera.GetOrthographicNearClip();
			out << YAML::Key << "OrthographicFar" << YAML::Value << camera.GetOrthographicFarClip();
			out << YAML::EndMap; // Camera

			out << YAML::Key << "Primary" << YAML::Value << cameraComponent.Primary;
			out << YAML::Key << "FixedAspectRatio" << YAML::Value << cameraComponent.FixedAspectRatio;
			// Fixed-aspect cameras never get OnViewportResize - persist the aspect or it reloads as 0.
			if (cameraComponent.FixedAspectRatio)
				out << YAML::Key << "AspectRatio" << YAML::Value << camera.GetAspectRatio();
			out << YAML::Key << "BackgroundColor" << YAML::Value << cameraComponent.BackgroundColor;
			out << YAML::Key << "BackgroundImagePath" << YAML::Value << GetNormalizedAssetPath(cameraComponent.BackgroundImagePath);
			out << YAML::Key << "BackgroundTilingFactor" << YAML::Value << cameraComponent.BackgroundTilingFactor;
			out << YAML::Key << "BackgroundFilterMode" << YAML::Value << static_cast<int>(cameraComponent.BackgroundFilterMode);
			out << YAML::Key << "MSAASamples" << YAML::Value << cameraComponent.MSAASamples;

			// Per-camera post-processing (was a single global project setting).
			{
				const auto& pp = cameraComponent.PostProcessing;
				out << YAML::Key << "PostProcessing" << YAML::Value;
				out << YAML::BeginMap; // PostProcessing
				out << YAML::Key << "EnablePostProcessing" << YAML::Value << pp.EnablePostProcessing;
				out << YAML::Key << "EnableBloom" << YAML::Value << pp.EnableBloom;
				out << YAML::Key << "BloomThreshold" << YAML::Value << pp.BloomThreshold;
				out << YAML::Key << "BloomIntensity" << YAML::Value << pp.BloomIntensity;
				out << YAML::Key << "BloomColor" << YAML::Value << pp.BloomColor;
				out << YAML::Key << "EnableVignette" << YAML::Value << pp.EnableVignette;
				out << YAML::Key << "VignetteIntensity" << YAML::Value << pp.VignetteIntensity;
				out << YAML::Key << "VignetteSmoothness" << YAML::Value << pp.VignetteSmoothness;
				out << YAML::Key << "VignetteColor" << YAML::Value << pp.VignetteColor;
				out << YAML::Key << "EnableTonemapping" << YAML::Value << pp.EnableTonemapping;
				out << YAML::Key << "Exposure" << YAML::Value << pp.Exposure;
				out << YAML::Key << "Contrast" << YAML::Value << pp.Contrast;
				out << YAML::Key << "Saturation" << YAML::Value << pp.Saturation;
				out << YAML::Key << "ColorGradingTint" << YAML::Value << pp.ColorGradingTint;
				out << YAML::EndMap; // PostProcessing
			}

			out << YAML::EndMap; // CameraComponent
		}

		if (entity.HasComponent<SpriteRendererComponent>())
		{
			out << YAML::Key << "SpriteRendererComponent";
			out << YAML::BeginMap; // SpriteRendererComponent

			auto& spriteRendererComponent = entity.GetComponent<SpriteRendererComponent>();
			out << YAML::Key << "Color" << YAML::Value << spriteRendererComponent.Color;

			if (spriteRendererComponent.Texture)
				out << YAML::Key << "TexturePath" << YAML::Value << GetNormalizedAssetPath(spriteRendererComponent.Texture->GetPath());

			if (!spriteRendererComponent.CustomShaderPath.empty())
				out << YAML::Key << "ShaderPath" << YAML::Value << GetNormalizedAssetPath(spriteRendererComponent.CustomShaderPath);

			out << YAML::Key << "FilterMode" << YAML::Value << static_cast<int>(spriteRendererComponent.FilterMode);
			out << YAML::Key << "TilingFactor" << YAML::Value << spriteRendererComponent.TilingFactor;
			out << YAML::Key << "SortingLayer" << YAML::Value << spriteRendererComponent.SortingLayer;
			out << YAML::Key << "SortingOrder" << YAML::Value << spriteRendererComponent.SortingOrder;
			out << YAML::Key << "AspectMode" << YAML::Value << static_cast<int>(spriteRendererComponent.AspectMode);

			out << YAML::EndMap; // SpriteRendererComponent
		}

		if (entity.HasComponent<CircleRendererComponent>())
		{
			out << YAML::Key << "CircleRendererComponent";
			out << YAML::BeginMap; // CircleRendererComponent

			auto& circleRendererComponent = entity.GetComponent<CircleRendererComponent>();
			out << YAML::Key << "Color" << YAML::Value << circleRendererComponent.Color;
			out << YAML::Key << "Thickness" << YAML::Value << circleRendererComponent.Thickness;
			out << YAML::Key << "Fade" << YAML::Value << circleRendererComponent.Fade;
			out << YAML::Key << "SortingLayer" << YAML::Value << circleRendererComponent.SortingLayer;
			out << YAML::Key << "SortingOrder" << YAML::Value << circleRendererComponent.SortingOrder;

			out << YAML::EndMap; // CircleRendererComponent
		}

		if (entity.HasComponent<MeshRendererComponent>())
		{
			out << YAML::Key << "MeshRendererComponent";
			out << YAML::BeginMap; // MeshRendererComponent

			auto& meshRendererComponent = entity.GetComponent<MeshRendererComponent>();
			if (!meshRendererComponent.MeshPath.empty())
				out << YAML::Key << "MeshPath" << YAML::Value << GetNormalizedAssetPath(meshRendererComponent.MeshPath);

			if (!meshRendererComponent.TexturePath.empty())
				out << YAML::Key << "TexturePath" << YAML::Value << GetNormalizedAssetPath(meshRendererComponent.TexturePath);

			out << YAML::Key << "FilterMode" << YAML::Value << static_cast<int>(meshRendererComponent.FilterMode);
			out << YAML::Key << "Color" << YAML::Value << meshRendererComponent.Color;
			out << YAML::Key << "TilingFactor" << YAML::Value << meshRendererComponent.TilingFactor;

			// PBR material
			out << YAML::Key << "Metallic" << YAML::Value << meshRendererComponent.Metallic;
			out << YAML::Key << "Roughness" << YAML::Value << meshRendererComponent.Roughness;
			out << YAML::Key << "AOFactor" << YAML::Value << meshRendererComponent.AOFactor;
			if (!meshRendererComponent.NormalTexturePath.empty())
				out << YAML::Key << "NormalTexturePath" << YAML::Value << GetNormalizedAssetPath(meshRendererComponent.NormalTexturePath);
			out << YAML::Key << "NormalScale" << YAML::Value << meshRendererComponent.NormalScale;
			if (!meshRendererComponent.ORMTexturePath.empty())
				out << YAML::Key << "ORMTexturePath" << YAML::Value << GetNormalizedAssetPath(meshRendererComponent.ORMTexturePath);
			if (!meshRendererComponent.EmissiveTexturePath.empty())
				out << YAML::Key << "EmissiveTexturePath" << YAML::Value << GetNormalizedAssetPath(meshRendererComponent.EmissiveTexturePath);
			out << YAML::Key << "EmissiveColor" << YAML::Value << meshRendererComponent.EmissiveColor;
			out << YAML::Key << "EmissiveStrength" << YAML::Value << meshRendererComponent.EmissiveStrength;

			out << YAML::EndMap; // MeshRendererComponent
		}

		if (entity.HasComponent<LightComponent>())
		{
			out << YAML::Key << "LightComponent";
			out << YAML::BeginMap; // LightComponent

			auto& lightComponent = entity.GetComponent<LightComponent>();
			out << YAML::Key << "Type" << YAML::Value << static_cast<int>(lightComponent.Type);
			out << YAML::Key << "Color" << YAML::Value << lightComponent.Color;
			out << YAML::Key << "Intensity" << YAML::Value << lightComponent.Intensity;
			out << YAML::Key << "Range" << YAML::Value << lightComponent.Range;
			out << YAML::Key << "InnerConeAngleDeg" << YAML::Value << lightComponent.InnerConeAngleDeg;
			out << YAML::Key << "OuterConeAngleDeg" << YAML::Value << lightComponent.OuterConeAngleDeg;

			out << YAML::EndMap; // LightComponent
		}

		if (entity.HasComponent<UICanvasComponent>())
		{
			out << YAML::Key << "UICanvasComponent";
			out << YAML::BeginMap;
			auto& canvas = entity.GetComponent<UICanvasComponent>();
			out << YAML::Key << "ReferenceResolution" << YAML::Value << canvas.ReferenceResolution;
			out << YAML::Key << "ScaleWithScreen" << YAML::Value << canvas.ScaleWithScreen;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<RectTransformComponent>())
		{
			out << YAML::Key << "RectTransformComponent";
			out << YAML::BeginMap;
			auto& rt = entity.GetComponent<RectTransformComponent>();
			out << YAML::Key << "Anchor" << YAML::Value << (int)rt.Anchor;
			out << YAML::Key << "Pivot" << YAML::Value << rt.Pivot;
			out << YAML::Key << "Order" << YAML::Value << rt.Order;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<UIImageComponent>())
		{
			out << YAML::Key << "UIImageComponent";
			out << YAML::BeginMap;
			auto& image = entity.GetComponent<UIImageComponent>();
			out << YAML::Key << "Color" << YAML::Value << image.Color;
			out << YAML::Key << "TexturePath" << YAML::Value << image.TexturePath;
			out << YAML::Key << "FilterMode" << YAML::Value << static_cast<int>(image.FilterMode);
			out << YAML::EndMap;
		}

		if (entity.HasComponent<UITextComponent>())
		{
			out << YAML::Key << "UITextComponent";
			out << YAML::BeginMap;
			auto& text = entity.GetComponent<UITextComponent>();
			out << YAML::Key << "Text" << YAML::Value << text.Text;
			out << YAML::Key << "FontPath" << YAML::Value << text.FontPath;
			out << YAML::Key << "FontSize" << YAML::Value << text.FontSize;
			out << YAML::Key << "Color" << YAML::Value << text.Color;
			out << YAML::Key << "Alignment" << YAML::Value << (int)text.Alignment;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<UIButtonComponent>())
		{
			out << YAML::Key << "UIButtonComponent";
			out << YAML::BeginMap;
			auto& button = entity.GetComponent<UIButtonComponent>();
			out << YAML::Key << "Color" << YAML::Value << button.Color;
			out << YAML::Key << "HoverColor" << YAML::Value << button.HoverColor;
			out << YAML::Key << "PressedColor" << YAML::Value << button.PressedColor;
			out << YAML::Key << "NormalTexturePath" << YAML::Value << button.NormalTexturePath;
			out << YAML::Key << "HoverTexturePath" << YAML::Value << button.HoverTexturePath;
			out << YAML::Key << "PressedTexturePath" << YAML::Value << button.PressedTexturePath;
			out << YAML::Key << "Label" << YAML::Value << button.Label;
			out << YAML::Key << "LabelSize" << YAML::Value << button.LabelSize;
			out << YAML::Key << "LabelColor" << YAML::Value << button.LabelColor;
			out << YAML::Key << "OnClick" << YAML::Value << button.OnClick;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<UIProgressBarComponent>())
		{
			out << YAML::Key << "UIProgressBarComponent";
			out << YAML::BeginMap;
			auto& bar = entity.GetComponent<UIProgressBarComponent>();
			out << YAML::Key << "Value" << YAML::Value << bar.Value;
			out << YAML::Key << "BackgroundColor" << YAML::Value << bar.BackgroundColor;
			out << YAML::Key << "FillColor" << YAML::Value << bar.FillColor;
			out << YAML::Key << "Padding" << YAML::Value << bar.Padding;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<TilemapComponent>())
		{
			out << YAML::Key << "TilemapComponent";
			out << YAML::BeginMap;
			auto& tm = entity.GetComponent<TilemapComponent>();
			out << YAML::Key << "TexturePath" << YAML::Value << tm.TexturePath;
			out << YAML::Key << "FilterMode" << YAML::Value << static_cast<int>(tm.FilterMode);
			out << YAML::Key << "TileSize" << YAML::Value << tm.TileSize;
				out << YAML::Key << "Tint" << YAML::Value << tm.Tint;
			out << YAML::Key << "SortingLayer" << YAML::Value << tm.SortingLayer;
			out << YAML::Key << "SortingOrder" << YAML::Value << tm.SortingOrder;
			out << YAML::Key << "Tiles" << YAML::Value << YAML::BeginSeq;
			for (const auto& [cell, idx] : tm.Tiles)
			{
				out << YAML::Flow << YAML::BeginSeq
					<< cell.first << cell.second << idx << YAML::EndSeq;
			}
			out << YAML::EndSeq;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<TilemapColliderComponent>())
		{
			out << YAML::Key << "TilemapColliderComponent";
			out << YAML::BeginMap;
			auto& tmc = entity.GetComponent<TilemapColliderComponent>();
			out << YAML::Key << "SolidTiles" << YAML::Value << YAML::Flow << YAML::BeginSeq;
			for (int idx : tmc.SolidTileIndices)
				out << idx;
			out << YAML::EndSeq;
			out << YAML::Key << "Friction" << YAML::Value << tmc.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << tmc.Restitution;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<RelationshipComponent>())
		{
			out << YAML::Key << "RelationshipComponent";
			out << YAML::BeginMap;
			auto& rc = entity.GetComponent<RelationshipComponent>();
			out << YAML::Key << "Parent" << YAML::Value << rc.Parent;
			out << YAML::Key << "Children" << YAML::Value << YAML::BeginSeq;
			for (auto childUUID : rc.Children)
				out << childUUID;
			out << YAML::EndSeq;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<ScriptComponent>())
		{
			out << YAML::Key << "ScriptComponent";
			out << YAML::BeginMap;
			auto& sc = entity.GetComponent<ScriptComponent>();
			out << YAML::Key << "ClassName" << YAML::Value << sc.ClassName;
			out << YAML::Key << "ScriptPaths" << YAML::Value << YAML::BeginSeq;
			for (const auto& path : sc.ScriptPaths)
				out << path;
			out << YAML::EndSeq;

			if (!sc.Fields.empty())
			{
				// sc.Fields is an unordered_map - emit sorted so the file is deterministic.
				std::vector<const std::pair<const std::string, std::vector<ScriptField>>*> sortedFields;
				sortedFields.reserve(sc.Fields.size());
				for (const auto& entry : sc.Fields)
					sortedFields.push_back(&entry);
				std::sort(sortedFields.begin(), sortedFields.end(),
					[](auto* a, auto* b) { return a->first < b->first; });

				out << YAML::Key << "PublicFields" << YAML::Value << YAML::BeginSeq;
				for (const auto* entry : sortedFields)
				{
					for (const auto& field : entry->second)
					{
						out << YAML::BeginMap;
						out << YAML::Key << "Script" << YAML::Value << entry->first;
						out << YAML::Key << "Name" << YAML::Value << field.Name;
						out << YAML::Key << "Type" << YAML::Value << (int)field.Type;
						out << YAML::Key << "UserModified" << YAML::Value << field.UserModified;
						switch (field.Type)
						{
						case ScriptFieldType::Float:  out << YAML::Key << "Value" << YAML::Value << field.FloatVal;  break;
						case ScriptFieldType::Int:    out << YAML::Key << "Value" << YAML::Value << field.IntVal;    break;
						case ScriptFieldType::Bool:   out << YAML::Key << "Value" << YAML::Value << field.BoolVal;   break;
						case ScriptFieldType::String: out << YAML::Key << "Value" << YAML::Value << field.StringVal; break;
						case ScriptFieldType::Vec2:   out << YAML::Key << "Value" << YAML::Value << field.FloatVal << YAML::Key << "Value2" << YAML::Value << field.FloatVal2; break;
						}
						out << YAML::EndMap;
					}
				}
				out << YAML::EndSeq;
			}

			out << YAML::EndMap;
		}

		if (entity.HasComponent<LifetimeComponent>())
		{
			out << YAML::Key << "LifetimeComponent";
			out << YAML::BeginMap;
			auto& lc = entity.GetComponent<LifetimeComponent>();
			out << YAML::Key << "Lifetime" << YAML::Value << lc.Lifetime;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<Rigidbody2DComponent>())
		{
			out << YAML::Key << "Rigidbody2DComponent";
			out << YAML::BeginMap; // Rigidbody2DComponent

			auto& rb2dComponent = entity.GetComponent<Rigidbody2DComponent>();
			out << YAML::Key << "BodyType" << YAML::Value << Rigidbody2DBodyTypeToString(rb2dComponent.Type);
			out << YAML::Key << "FixedRotation" << YAML::Value << rb2dComponent.FixedRotation;
			out << YAML::Key << "Mass" << YAML::Value << rb2dComponent.Mass;

			out << YAML::EndMap; // Rigidbody2DComponent
		}

		if (entity.HasComponent<BoxCollider2DComponent>())
		{
			out << YAML::Key << "BoxCollider2DComponent";
			out << YAML::BeginMap; // BoxCollider2DComponent

			auto& bc2dComponent = entity.GetComponent<BoxCollider2DComponent>();
			out << YAML::Key << "Offset" << YAML::Value << bc2dComponent.Offset;
			out << YAML::Key << "Size" << YAML::Value << bc2dComponent.Size;
			out << YAML::Key << "Density" << YAML::Value << bc2dComponent.Density;
			out << YAML::Key << "Friction" << YAML::Value << bc2dComponent.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << bc2dComponent.Restitution;
			out << YAML::Key << "RestitutionThreshold" << YAML::Value << bc2dComponent.RestitutionThreshold;
			out << YAML::Key << "IsTrigger" << YAML::Value << bc2dComponent.IsTrigger;

			out << YAML::EndMap; // BoxCollider2DComponent
		}

		if (entity.HasComponent<CircleCollider2DComponent>())
		{
			out << YAML::Key << "CircleCollider2DComponent";
			out << YAML::BeginMap; // CircleCollider2DComponent

			auto& cc2dComponent = entity.GetComponent<CircleCollider2DComponent>();
			out << YAML::Key << "Offset" << YAML::Value << cc2dComponent.Offset;
			out << YAML::Key << "Radius" << YAML::Value << cc2dComponent.Radius;
			out << YAML::Key << "Density" << YAML::Value << cc2dComponent.Density;
			out << YAML::Key << "Friction" << YAML::Value << cc2dComponent.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << cc2dComponent.Restitution;
			out << YAML::Key << "RestitutionThreshold" << YAML::Value << cc2dComponent.RestitutionThreshold;
			out << YAML::Key << "IsTrigger" << YAML::Value << cc2dComponent.IsTrigger;

			out << YAML::EndMap; // CircleCollider2DComponent
		}

		if (entity.HasComponent<AnimatorComponent>())
		{
			out << YAML::Key << "AnimatorComponent";
			out << YAML::BeginMap; // AnimatorComponent

			auto& animator = entity.GetComponent<AnimatorComponent>();
			out << YAML::Key << "CurrentClip" << YAML::Value << animator.CurrentClip;
			out << YAML::Key << "FramePivot" << YAML::Value << animator.FramePivot;

			// animator.Clips is an unordered_map - emit sorted for deterministic output.
			std::vector<const std::pair<const std::string, AnimationClip>*> sortedClips;
			sortedClips.reserve(animator.Clips.size());
			for (const auto& clipEntry : animator.Clips)
				sortedClips.push_back(&clipEntry);
			std::sort(sortedClips.begin(), sortedClips.end(),
				[](auto* a, auto* b) { return a->first < b->first; });

			out << YAML::Key << "Clips" << YAML::Value << YAML::BeginSeq;
			for (const auto* clipEntry : sortedClips)
			{
				const auto& clip = clipEntry->second;
				out << YAML::BeginMap;
				out << YAML::Key << "Name" << YAML::Value << clip.Name;
				out << YAML::Key << "TexturePath" << YAML::Value << GetNormalizedAssetPath(clip.TexturePath);
				out << YAML::Key << "Columns" << YAML::Value << clip.Columns;
				out << YAML::Key << "Rows" << YAML::Value << clip.Rows;
				out << YAML::Key << "StartFrame" << YAML::Value << clip.StartFrame;
				out << YAML::Key << "EndFrame" << YAML::Value << clip.EndFrame;
				out << YAML::Key << "FPS" << YAML::Value << clip.FPS;
				out << YAML::Key << "Loop" << YAML::Value << clip.Loop;

				out << YAML::Key << "KeyframeImagePaths" << YAML::Value << YAML::BeginSeq;
				for (auto& kfPath : clip.KeyframeImagePaths)
					out << GetNormalizedAssetPath(kfPath);
				out << YAML::EndSeq;

				out << YAML::EndMap;
			}
			out << YAML::EndSeq;

			out << YAML::EndMap; // AnimatorComponent
		}

		if (entity.HasComponent<ParticleSystemComponent>())
		{
			out << YAML::Key << "ParticleSystemComponent";
			out << YAML::BeginMap;
			auto& ps = entity.GetComponent<ParticleSystemComponent>();
			out << YAML::Key << "Emitting" << YAML::Value << ps.Emitting;
			out << YAML::Key << "SpawnRate" << YAML::Value << ps.SpawnRate;
			out << YAML::Key << "LifetimeMin" << YAML::Value << ps.LifetimeMin;
			out << YAML::Key << "LifetimeMax" << YAML::Value << ps.LifetimeMax;
			out << YAML::Key << "SpeedMin" << YAML::Value << ps.SpeedMin;
			out << YAML::Key << "SpeedMax" << YAML::Value << ps.SpeedMax;
			out << YAML::Key << "DirectionAngleDeg" << YAML::Value << ps.DirectionAngleDeg;
			out << YAML::Key << "DirectionSpreadDeg" << YAML::Value << ps.DirectionSpreadDeg;
			out << YAML::Key << "EmissionRadius" << YAML::Value << ps.EmissionRadius;
			out << YAML::Key << "GravityY" << YAML::Value << ps.GravityY;
			out << YAML::Key << "ColorStart" << YAML::Value << ps.ColorStart;
			out << YAML::Key << "ColorEnd" << YAML::Value << ps.ColorEnd;
			out << YAML::Key << "SizeStart" << YAML::Value << ps.SizeStart;
			out << YAML::Key << "SizeEnd" << YAML::Value << ps.SizeEnd;
			out << YAML::Key << "MaxParticles" << YAML::Value << ps.MaxParticles;
			out << YAML::Key << "SortingLayer" << YAML::Value << ps.SortingLayer;
			out << YAML::Key << "SortingOrder" << YAML::Value << ps.SortingOrder;
			if (ps.Texture)
				out << YAML::Key << "TexturePath" << YAML::Value << GetNormalizedAssetPath(ps.TexturePath);
			out << YAML::Key << "FilterMode" << YAML::Value << (int)ps.FilterMode;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<PolygonCollider2DComponent>())
		{
			out << YAML::Key << "PolygonCollider2DComponent";
			out << YAML::BeginMap;
			auto& pc2dComponent = entity.GetComponent<PolygonCollider2DComponent>();
			out << YAML::Key << "Offset" << YAML::Value << pc2dComponent.Offset;
			out << YAML::Key << "Density" << YAML::Value << pc2dComponent.Density;
			out << YAML::Key << "Friction" << YAML::Value << pc2dComponent.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << pc2dComponent.Restitution;
			out << YAML::Key << "RestitutionThreshold" << YAML::Value << pc2dComponent.RestitutionThreshold;
			out << YAML::Key << "IsTrigger" << YAML::Value << pc2dComponent.IsTrigger;
			out << YAML::Key << "Vertices" << YAML::Value << YAML::BeginSeq;
			for (const auto& v : pc2dComponent.Vertices)
				out << v;
			out << YAML::EndSeq;
			out << YAML::EndMap;
		}

		if (entity.HasComponent<Rigidbody3DComponent>())
		{
			out << YAML::Key << "Rigidbody3DComponent";
			out << YAML::BeginMap; // Rigidbody3DComponent

			auto& rb3dComponent = entity.GetComponent<Rigidbody3DComponent>();
			out << YAML::Key << "BodyType" << YAML::Value << Rigidbody3DBodyTypeToString(rb3dComponent.Type);
			out << YAML::Key << "FixedRotation" << YAML::Value << rb3dComponent.FixedRotation;
			out << YAML::Key << "Mass" << YAML::Value << rb3dComponent.Mass;
			out << YAML::Key << "LinearDamping" << YAML::Value << rb3dComponent.LinearDamping;
			out << YAML::Key << "AngularDamping" << YAML::Value << rb3dComponent.AngularDamping;

			out << YAML::EndMap; // Rigidbody3DComponent
		}

		if (entity.HasComponent<BoxCollider3DComponent>())
		{
			out << YAML::Key << "BoxCollider3DComponent";
			out << YAML::BeginMap; // BoxCollider3DComponent

			auto& bc3dComponent = entity.GetComponent<BoxCollider3DComponent>();
			out << YAML::Key << "Offset" << YAML::Value << bc3dComponent.Offset;
			out << YAML::Key << "HalfSize" << YAML::Value << bc3dComponent.HalfSize;
			out << YAML::Key << "Density" << YAML::Value << bc3dComponent.Density;
			out << YAML::Key << "Friction" << YAML::Value << bc3dComponent.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << bc3dComponent.Restitution;
			out << YAML::Key << "IsTrigger" << YAML::Value << bc3dComponent.IsTrigger;

			out << YAML::EndMap; // BoxCollider3DComponent
		}

		if (entity.HasComponent<SphereCollider3DComponent>())
		{
			out << YAML::Key << "SphereCollider3DComponent";
			out << YAML::BeginMap; // SphereCollider3DComponent

			auto& sc3dComponent = entity.GetComponent<SphereCollider3DComponent>();
			out << YAML::Key << "Offset" << YAML::Value << sc3dComponent.Offset;
			out << YAML::Key << "Radius" << YAML::Value << sc3dComponent.Radius;
			out << YAML::Key << "Density" << YAML::Value << sc3dComponent.Density;
			out << YAML::Key << "Friction" << YAML::Value << sc3dComponent.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << sc3dComponent.Restitution;
			out << YAML::Key << "IsTrigger" << YAML::Value << sc3dComponent.IsTrigger;

			out << YAML::EndMap; // SphereCollider3DComponent
		}

		if (entity.HasComponent<CapsuleCollider3DComponent>())
		{
			out << YAML::Key << "CapsuleCollider3DComponent";
			out << YAML::BeginMap; // CapsuleCollider3DComponent

			auto& cc3dComponent = entity.GetComponent<CapsuleCollider3DComponent>();
			out << YAML::Key << "Offset" << YAML::Value << cc3dComponent.Offset;
			out << YAML::Key << "Radius" << YAML::Value << cc3dComponent.Radius;
			out << YAML::Key << "Height" << YAML::Value << cc3dComponent.Height;
			out << YAML::Key << "Density" << YAML::Value << cc3dComponent.Density;
			out << YAML::Key << "Friction" << YAML::Value << cc3dComponent.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << cc3dComponent.Restitution;
			out << YAML::Key << "IsTrigger" << YAML::Value << cc3dComponent.IsTrigger;

			out << YAML::EndMap; // CapsuleCollider3DComponent
		}

		out << YAML::EndMap; // Entity
	}

	bool SceneSerializer::Serialize(const std::string& filepath)
	{
		YAML::Emitter out;
		out << YAML::BeginMap; // Scene
		out << YAML::Key << "Version" << YAML::Value << WF_SCENE_FORMAT_VERSION;
		out << YAML::Key << "Scene" << YAML::Value << m_Scene->GetName();
		out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq;

		auto view = m_Scene->m_Registry.view<TagComponent>();

		// Emit in UUID order - deterministic file, and registry order matches the save.
		std::vector<entt::entity> sortedEntities;
		sortedEntities.reserve(view.size());
		for (auto entityID : view)
			sortedEntities.push_back(entityID);
		std::sort(sortedEntities.begin(), sortedEntities.end(),
			[this](entt::entity a, entt::entity b)
			{
				return (uint64_t)m_Scene->m_Registry.get<IDComponent>(a).ID
					< (uint64_t)m_Scene->m_Registry.get<IDComponent>(b).ID;
			});

		for (auto entityID : sortedEntities)
		{
			Entity entity = { entityID, m_Scene.get() };
			if (!entity)
				continue;

			SerializeEntity(out, entity);
		}
		out << YAML::EndSeq;
		out << YAML::EndMap; // Scene

		std::ofstream fout(filepath);
		fout << out.c_str();
		if (!fout)
		{
			WF_CORE_ERROR("Failed to write scene file '{0}' (disk full or file locked?)", filepath);
			return false;
		}
		return true;
	}

	bool SceneSerializer::Deserialize(const std::string& filepath)
	{
		YAML::Node data;
		try
		{
			std::string yamlContent = VFS::ReadFileAsString(filepath);
			if (!yamlContent.empty())
			{
				data = YAML::Load(yamlContent);
			}
			else
			{
				data = YAML::LoadFile(filepath);
			}
		}
		catch (const YAML::Exception& e)
		{
			// Catches ParserException, BadFile, etc - a corrupt scene must fail to load, not kill the process.
			WF_CORE_ERROR("Failed to load scene file '{0}'\n     {1}", filepath, e.what());
			return false;
		}

		if (!data["Scene"])
			return false;

		int formatVersion = data["Version"] ? data["Version"].as<int>(1) : 1;
		WF_CORE_TRACE("Scene format version {0}", formatVersion);

		std::string sceneName;
		try { sceneName = data["Scene"].as<std::string>(); }
		catch (const YAML::Exception&) { sceneName = "Scene"; }
		m_Scene->SetName(sceneName);
		WF_CORE_TRACE("Deserializing scene '{0}'", sceneName);

		auto entities = data["Entities"];
		if (entities)
		{
			// Shared per-load cache for the recursive script lookup (see FindScriptAnywhere).
			ScriptScanCache scriptScan;

			for (auto entity : entities)
			{
			// One malformed entity must not take the whole load down - skip and continue.
			try
			{
				uint64_t uuid = entity["Entity"].as<uint64_t>();

				std::string name;
				auto tagComponent = entity["TagComponent"];
				if (tagComponent)
					name = tagComponent["Tag"].as<std::string>();
				WF_CORE_TRACE("Deserialized entity with ID = {0}, name = {1}", uuid, name);

				Entity deserializedEntity = m_Scene->CreateEntityWithUUID(uuid, name);
				if (entity["Disabled"] && entity["Disabled"].as<bool>(false))
					m_Scene->SetEntityHidden(deserializedEntity, true);

				DeserializeEntityComponents(m_Scene.get(), deserializedEntity, entity, /*isPrefab=*/false, scriptScan);
			}
			catch (const YAML::Exception& e)
			{
				WF_CORE_ERROR("Scene '{0}': skipping malformed entity entry: {1}",
					filepath, e.what());
			}
			catch (const std::exception& e)
			{
				WF_CORE_ERROR("Scene '{0}': skipping entity entry: {1}",
					filepath, e.what());
			}
			}
		}

		return true;
	}


	bool SceneSerializer::SerializeEntityToPrefab(Entity entity, const std::string& filepath)
	{
		if (!entity) return false;

		// Depth-capped descendant collection - a hand-edited cycle must not hang serialization.
		std::vector<Entity> descendants;
		std::vector<UUID> stack{ entity.GetUUID() };
		int depth = 0;
		while (!stack.empty() && depth < 256)
		{
			UUID current = stack.back();
			stack.pop_back();
			Entity e = entity.GetScene()->GetEntityByUUID(current);
			if (!e || !e.HasComponent<RelationshipComponent>())
				continue;
			for (UUID childUUID : e.GetComponent<RelationshipComponent>().Children)
			{
				Entity child = entity.GetScene()->GetEntityByUUID(childUUID);
				if (child)
				{
					descendants.push_back(child);
					stack.push_back(childUUID);
				}
			}
			depth++;
		}

		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "Version" << YAML::Value << WF_SCENE_FORMAT_VERSION;
		out << YAML::Key << "Prefab" << YAML::Value << entity.GetComponent<TagComponent>().Tag;
		out << YAML::Key << "Entity" << YAML::Value;
		SerializeEntity(out, entity);

		// Embed descendants so the hierarchy survives the round trip.
		if (!descendants.empty())
		{
			out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq;
			for (auto& child : descendants)
				SerializeEntity(out, child);
			out << YAML::EndSeq;
		}
		out << YAML::EndMap;

		std::ofstream fout(filepath);
		fout << out.c_str();
		if (!fout)
		{
			WF_CORE_ERROR("Failed to write prefab file '{0}'", filepath);
			return false;
		}
		return true;
	}

	// Shared by prefab root and children; RelationshipComponent is rebuilt later from serialized UUIDs.
	// Per-load cache for the recursive script lookup below.
	static void DeserializeEntityComponents(Scene* scene, Entity& deserializedEntity, const YAML::Node& entityNode,
		bool isPrefab, ScriptScanCache& scanCache)
	{
		// ONE reader for scenes and prefab instances (they used to be hand-copied and had drifted:
		// prefabs silently dropped Tilemaps and FramePivot). Differences are gated on isPrefab.
		if (entityNode["Disabled"] && entityNode["Disabled"].as<bool>(false))
			scene->SetEntityHidden(deserializedEntity, true);

		// Prefab hierarchies are rebuilt by the caller through ParentEntity - a copied Relationship would dangle.
		if (!isPrefab)
		{
			auto relationshipComponent = entityNode["RelationshipComponent"];
			if (relationshipComponent)
			{
				auto& rc = deserializedEntity.AddComponent<RelationshipComponent>();
				rc.Parent = relationshipComponent["Parent"].as<uint64_t>();
				auto children = relationshipComponent["Children"];
				if (children)
				{
					for (auto child : children)
						rc.Children.push_back(child.as<uint64_t>());
				}
			}
		}

		auto transformComponent = entityNode["TransformComponent"];
		if (transformComponent)
		{
			auto& tc = deserializedEntity.GetComponent<TransformComponent>();
			tc.Translation = transformComponent["Translation"].as<glm::vec3>();
			tc.Rotation = transformComponent["Rotation"].as<glm::vec3>();
			tc.Scale = transformComponent["Scale"].as<glm::vec3>();
		}

		auto cameraComponent = entityNode["CameraComponent"];
		if (cameraComponent && cameraComponent.IsMap())
		{
			auto& cc = deserializedEntity.AddComponent<CameraComponent>();

			const auto& cameraProps = cameraComponent["Camera"];
			if (cameraProps)
			{
				if (cameraProps["ProjectionType"])
					cc.Camera.SetProjectionType(static_cast<SceneCamera::ProjectionType>(cameraProps["ProjectionType"].as<int>(1)));
				if (cameraProps["PerspectiveFov"])
					cc.Camera.SetPerspectiveVerticalFOV(cameraProps["PerspectiveFov"].as<float>(45.0f));
				if (cameraProps["PerspectiveNear"])
					cc.Camera.SetPerspectiveNearClip(cameraProps["PerspectiveNear"].as<float>(0.01f));
				if (cameraProps["PerspectiveFar"])
					cc.Camera.SetPerspectiveFarClip(cameraProps["PerspectiveFar"].as<float>(1000.0f));
				if (cameraProps["OrthographicSize"])
					cc.Camera.SetOrthographicSize(cameraProps["OrthographicSize"].as<float>(10.0f));
				if (cameraProps["OrthographicNear"])
					cc.Camera.SetOrthographicNearClip(cameraProps["OrthographicNear"].as<float>(-1.0f));
				if (cameraProps["OrthographicFar"])
					cc.Camera.SetOrthographicFarClip(cameraProps["OrthographicFar"].as<float>(1.0f));
			}

			if (cameraComponent["Primary"])
				cc.Primary = cameraComponent["Primary"].as<bool>(true);
			if (cameraComponent["FixedAspectRatio"])
				cc.FixedAspectRatio = cameraComponent["FixedAspectRatio"].as<bool>(false);
			if (cc.FixedAspectRatio)
			{
				float aspect = cameraComponent["AspectRatio"]
					? cameraComponent["AspectRatio"].as<float>(16.0f / 9.0f)
					: 16.0f / 9.0f;
				if (aspect > 0.0f)
					cc.Camera.SetAspectRatio(aspect);
			}
			if (cameraComponent["BackgroundColor"])
				cc.BackgroundColor = cameraComponent["BackgroundColor"].as<glm::vec4>();
			if (cameraComponent["BackgroundTilingFactor"])
				cc.BackgroundTilingFactor = cameraComponent["BackgroundTilingFactor"].as<glm::vec2>();
			if (cameraComponent["BackgroundFilterMode"])
				cc.BackgroundFilterMode = static_cast<TextureFilter>(cameraComponent["BackgroundFilterMode"].as<int>());
			if (cameraComponent["BackgroundImagePath"])
			{
				cc.BackgroundImagePath = cameraComponent["BackgroundImagePath"].as<std::string>();
				if (!cc.BackgroundImagePath.empty())
				{
					std::filesystem::path resolved = ResolveTexturePath(cc.BackgroundImagePath);
					if (std::filesystem::exists(resolved))
						cc.BackgroundImage = Texture2D::Create(resolved.string(), cc.BackgroundFilterMode);
				}
			}

			if (cameraComponent["PostProcessing"])
				DeserializePostProcessing(cameraComponent["PostProcessing"], cc.PostProcessing);

			// MSAA samples (1 = off, 2/4/8); snap unknown values onto the nearest valid count.
			if (cameraComponent["MSAASamples"])
			{
				int samples = cameraComponent["MSAASamples"].as<int>(4);
				switch (samples)
				{
				case 2: case 4: case 8:
					cc.MSAASamples = samples;
					break;
				default:
					cc.MSAASamples = (samples <= 1) ? 1 : 4;
					break;
				}
			}
		}

		auto spriteRendererComponent = entityNode["SpriteRendererComponent"];
		if (spriteRendererComponent)
		{
			auto& src = deserializedEntity.AddComponent<SpriteRendererComponent>();
			src.Color = spriteRendererComponent["Color"].as<glm::vec4>();

			if (spriteRendererComponent["TexturePath"])
			{
				std::string texturePath = spriteRendererComponent["TexturePath"].as<std::string>();
				std::filesystem::path p(texturePath);
				std::string ext = p.extension().string();
				std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
				if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga")
				{
					std::filesystem::path resolved = ResolveTexturePath(texturePath);
					src.Texture = Texture2D::Create(resolved.string(), src.FilterMode);
				}
			}

			if (spriteRendererComponent["ShaderPath"])
				src.CustomShaderPath = spriteRendererComponent["ShaderPath"].as<std::string>();

			if (spriteRendererComponent["FilterMode"])
			{
				int filterModeValue = spriteRendererComponent["FilterMode"].as<int>();
				src.FilterMode = static_cast<Waffle::TextureFilter>(filterModeValue);
				if (src.Texture)
				{
					std::string currentTexturePath = src.Texture->GetPath();
					src.Texture = Texture2D::Create(currentTexturePath, src.FilterMode);
				}
			}

			if (spriteRendererComponent["TilingFactor"])
				src.TilingFactor = spriteRendererComponent["TilingFactor"].as<glm::vec2>();
			if (spriteRendererComponent["SortingLayer"])
				src.SortingLayer = spriteRendererComponent["SortingLayer"].as<int>(0);
			if (spriteRendererComponent["SortingOrder"])
				src.SortingOrder = spriteRendererComponent["SortingOrder"].as<int>(0);
			if (spriteRendererComponent["AspectMode"])
				src.AspectMode = static_cast<SpriteAspectMode>(spriteRendererComponent["AspectMode"].as<int>(0));
		}

		auto circleRendererComponent = entityNode["CircleRendererComponent"];
		if (circleRendererComponent)
		{
			auto& crc = deserializedEntity.AddComponent<CircleRendererComponent>();
			crc.Color = circleRendererComponent["Color"].as<glm::vec4>();
			crc.Thickness = circleRendererComponent["Thickness"].as<float>();
			crc.Fade = circleRendererComponent["Fade"].as<float>();
			if (circleRendererComponent["SortingLayer"])
				crc.SortingLayer = circleRendererComponent["SortingLayer"].as<int>(0);
			if (circleRendererComponent["SortingOrder"])
				crc.SortingOrder = circleRendererComponent["SortingOrder"].as<int>(0);
		}

		auto meshRendererComponent = entityNode["MeshRendererComponent"];
		if (meshRendererComponent)
		{
			auto& mrc = deserializedEntity.AddComponent<MeshRendererComponent>();
			if (meshRendererComponent["MeshPath"])
				mrc.MeshPath = meshRendererComponent["MeshPath"].as<std::string>();
			if (meshRendererComponent["TexturePath"])
			{
				mrc.TexturePath = meshRendererComponent["TexturePath"].as<std::string>();
				std::filesystem::path resolved = ResolveTexturePath(mrc.TexturePath);
				if (!resolved.empty() && (std::filesystem::exists(resolved) || VFS::Exists(resolved)))
					mrc.Texture = Texture2D::Create(resolved.string(), mrc.FilterMode);
			}
			if (meshRendererComponent["FilterMode"])
			{
				mrc.FilterMode = static_cast<Waffle::TextureFilter>(meshRendererComponent["FilterMode"].as<int>());
				if (mrc.Texture)
				{
					std::string currentTexturePath = mrc.Texture->GetPath();
					mrc.Texture = Texture2D::Create(currentTexturePath, mrc.FilterMode);
				}
			}
			if (meshRendererComponent["Color"])
				mrc.Color = meshRendererComponent["Color"].as<glm::vec4>();
			if (meshRendererComponent["TilingFactor"])
				mrc.TilingFactor = meshRendererComponent["TilingFactor"].as<glm::vec2>();

			// PBR material. Every key is optional so old scenes load with defaults.
			if (meshRendererComponent["Metallic"])
				mrc.Metallic = meshRendererComponent["Metallic"].as<float>(0.0f);
			if (meshRendererComponent["Roughness"])
			{
				mrc.Roughness = meshRendererComponent["Roughness"].as<float>(0.5f);
			}
			else if (meshRendererComponent["Shininess"])
			{
				// Migration: scenes written before PBR carried a Blinn-Phong specular exponent.
				// sqrt(2 / (s + 2)) converts the exponent to an approximately matching roughness
				// (the inverse of the Beckmann/GGX equivalence s ≈ 2/r² - 2).
				float shininess = meshRendererComponent["Shininess"].as<float>(32.0f);
				mrc.Roughness = glm::clamp(glm::sqrt(2.0f / (glm::max(shininess, 1.0f) + 2.0f)), 0.045f, 1.0f);
			}
			if (meshRendererComponent["AOFactor"])
				mrc.AOFactor = meshRendererComponent["AOFactor"].as<float>(1.0f);
			if (meshRendererComponent["NormalScale"])
				mrc.NormalScale = meshRendererComponent["NormalScale"].as<float>(1.0f);
			if (meshRendererComponent["EmissiveColor"])
				mrc.EmissiveColor = meshRendererComponent["EmissiveColor"].as<glm::vec3>();
			if (meshRendererComponent["EmissiveStrength"])
				mrc.EmissiveStrength = meshRendererComponent["EmissiveStrength"].as<float>(1.0f);

			// Optional maps (created after FilterMode was read above, so it applies here too).
			if (meshRendererComponent["NormalTexturePath"])
			{
				mrc.NormalTexturePath = meshRendererComponent["NormalTexturePath"].as<std::string>();
				std::filesystem::path resolved = ResolveTexturePath(mrc.NormalTexturePath);
				if (!resolved.empty() && (std::filesystem::exists(resolved) || VFS::Exists(resolved)))
					mrc.NormalTexture = Texture2D::Create(resolved.string(), mrc.FilterMode);
			}
			if (meshRendererComponent["ORMTexturePath"])
			{
				mrc.ORMTexturePath = meshRendererComponent["ORMTexturePath"].as<std::string>();
				std::filesystem::path resolved = ResolveTexturePath(mrc.ORMTexturePath);
				if (!resolved.empty() && (std::filesystem::exists(resolved) || VFS::Exists(resolved)))
					mrc.ORMTexture = Texture2D::Create(resolved.string(), mrc.FilterMode);
			}
			if (meshRendererComponent["EmissiveTexturePath"])
			{
				mrc.EmissiveTexturePath = meshRendererComponent["EmissiveTexturePath"].as<std::string>();
				std::filesystem::path resolved = ResolveTexturePath(mrc.EmissiveTexturePath);
				if (!resolved.empty() && (std::filesystem::exists(resolved) || VFS::Exists(resolved)))
					mrc.EmissiveTexture = Texture2D::Create(resolved.string(), mrc.FilterMode);
			}
		}

		auto lightComponent = entityNode["LightComponent"];
		if (lightComponent)
		{
			auto& light = deserializedEntity.AddComponent<LightComponent>();
			if (lightComponent["Type"])
				light.Type = static_cast<LightComponent::LightType>(lightComponent["Type"].as<int>());
			if (lightComponent["Color"])
				light.Color = lightComponent["Color"].as<glm::vec3>();
			if (lightComponent["Intensity"])
				light.Intensity = lightComponent["Intensity"].as<float>();
			if (lightComponent["Range"])
				light.Range = lightComponent["Range"].as<float>();
			if (lightComponent["InnerConeAngleDeg"])
				light.InnerConeAngleDeg = lightComponent["InnerConeAngleDeg"].as<float>();
			if (lightComponent["OuterConeAngleDeg"])
				light.OuterConeAngleDeg = lightComponent["OuterConeAngleDeg"].as<float>();
		}

		auto rigidbody3DComponent = entityNode["Rigidbody3DComponent"];
		if (rigidbody3DComponent)
		{
			auto& rb3d = deserializedEntity.AddComponent<Rigidbody3DComponent>();
			rb3d.Type = Rigidbody3DFromString(rigidbody3DComponent["BodyType"] ? rigidbody3DComponent["BodyType"].as<std::string>() : "Static");
			if (rigidbody3DComponent["FixedRotation"])
				rb3d.FixedRotation = rigidbody3DComponent["FixedRotation"].as<bool>();
			if (rigidbody3DComponent["Mass"])
				rb3d.Mass = rigidbody3DComponent["Mass"].as<float>();
			if (rigidbody3DComponent["LinearDamping"])
				rb3d.LinearDamping = rigidbody3DComponent["LinearDamping"].as<float>();
			if (rigidbody3DComponent["AngularDamping"])
				rb3d.AngularDamping = rigidbody3DComponent["AngularDamping"].as<float>();
		}

		auto boxCollider3DComponent = entityNode["BoxCollider3DComponent"];
		if (boxCollider3DComponent)
		{
			auto& bc3d = deserializedEntity.AddComponent<BoxCollider3DComponent>();
			if (boxCollider3DComponent["Offset"])
				bc3d.Offset = boxCollider3DComponent["Offset"].as<glm::vec3>();
			if (boxCollider3DComponent["HalfSize"])
				bc3d.HalfSize = boxCollider3DComponent["HalfSize"].as<glm::vec3>();
			if (boxCollider3DComponent["Density"])
				bc3d.Density = boxCollider3DComponent["Density"].as<float>();
			if (boxCollider3DComponent["Friction"])
				bc3d.Friction = boxCollider3DComponent["Friction"].as<float>();
			if (boxCollider3DComponent["Restitution"])
				bc3d.Restitution = boxCollider3DComponent["Restitution"].as<float>();
			if (boxCollider3DComponent["IsTrigger"])
				bc3d.IsTrigger = boxCollider3DComponent["IsTrigger"].as<bool>();
		}

		auto sphereCollider3DComponent = entityNode["SphereCollider3DComponent"];
		if (sphereCollider3DComponent)
		{
			auto& sc3d = deserializedEntity.AddComponent<SphereCollider3DComponent>();
			if (sphereCollider3DComponent["Offset"])
				sc3d.Offset = sphereCollider3DComponent["Offset"].as<glm::vec3>();
			if (sphereCollider3DComponent["Radius"])
				sc3d.Radius = sphereCollider3DComponent["Radius"].as<float>();
			if (sphereCollider3DComponent["Density"])
				sc3d.Density = sphereCollider3DComponent["Density"].as<float>();
			if (sphereCollider3DComponent["Friction"])
				sc3d.Friction = sphereCollider3DComponent["Friction"].as<float>();
			if (sphereCollider3DComponent["Restitution"])
				sc3d.Restitution = sphereCollider3DComponent["Restitution"].as<float>();
			if (sphereCollider3DComponent["IsTrigger"])
				sc3d.IsTrigger = sphereCollider3DComponent["IsTrigger"].as<bool>();
		}

		auto capsuleCollider3DComponent = entityNode["CapsuleCollider3DComponent"];
		if (capsuleCollider3DComponent)
		{
			auto& cc3d = deserializedEntity.AddComponent<CapsuleCollider3DComponent>();
			if (capsuleCollider3DComponent["Offset"])
				cc3d.Offset = capsuleCollider3DComponent["Offset"].as<glm::vec3>();
			if (capsuleCollider3DComponent["Radius"])
				cc3d.Radius = capsuleCollider3DComponent["Radius"].as<float>();
			if (capsuleCollider3DComponent["Height"])
				cc3d.Height = capsuleCollider3DComponent["Height"].as<float>();
			if (capsuleCollider3DComponent["Density"])
				cc3d.Density = capsuleCollider3DComponent["Density"].as<float>();
			if (capsuleCollider3DComponent["Friction"])
				cc3d.Friction = capsuleCollider3DComponent["Friction"].as<float>();
			if (capsuleCollider3DComponent["Restitution"])
				cc3d.Restitution = capsuleCollider3DComponent["Restitution"].as<float>();
			if (capsuleCollider3DComponent["IsTrigger"])
				cc3d.IsTrigger = capsuleCollider3DComponent["IsTrigger"].as<bool>();
		}

		auto canvasNode = entityNode["UICanvasComponent"];
		if (canvasNode)
		{
			auto& canvas = deserializedEntity.AddComponent<UICanvasComponent>();
			canvas.ReferenceResolution = canvasNode["ReferenceResolution"].as<glm::vec2>(glm::vec2(1920.0f, 1080.0f));
			canvas.ScaleWithScreen = canvasNode["ScaleWithScreen"].as<bool>(true);
		}

		auto rtNode = entityNode["RectTransformComponent"];
		if (rtNode)
		{
			auto& rt = deserializedEntity.AddComponent<RectTransformComponent>();
			rt.Pivot = rtNode["Pivot"].as<glm::vec2>(glm::vec2(0.5f, 0.5f));
			rt.Anchor = (UIAnchor)rtNode["Anchor"].as<int>((int)UIAnchor::MiddleCenter);
			rt.Order = rtNode["Order"].as<int>(0);
		}

		auto uiImageNode = entityNode["UIImageComponent"];
		if (uiImageNode)
		{
			auto& uiImage = deserializedEntity.AddComponent<UIImageComponent>();
			uiImage.Color = uiImageNode["Color"].as<glm::vec4>(glm::vec4(1.0f));
			if (uiImageNode["TexturePath"])
			{
				std::string p = uiImageNode["TexturePath"].as<std::string>();
				std::filesystem::path r = ResolveTexturePath(p);
				if (!r.empty() && (std::filesystem::exists(r) || VFS::Exists(r)))
					uiImage.Texture = Texture2D::Create(r.string(), TextureFilter::Linear);
				uiImage.TexturePath = p;
			}
			if (uiImageNode["FilterMode"])
				uiImage.FilterMode = (TextureFilter)uiImageNode["FilterMode"].as<int>(0);
		}

		auto uiTextNode = entityNode["UITextComponent"];
		if (uiTextNode)
		{
			auto& uiText = deserializedEntity.AddComponent<UITextComponent>();
			uiText.Text = uiTextNode["Text"].as<std::string>("Text");
			if (uiTextNode["FontPath"])
				uiText.FontPath = uiTextNode["FontPath"].as<std::string>("");
			uiText.FontSize = uiTextNode["FontSize"].as<float>(28.0f);
			uiText.Color = uiTextNode["Color"].as<glm::vec4>(glm::vec4(1.0f));
			uiText.Alignment = (UITextAlignment)uiTextNode["Alignment"].as<int>(0);
		}

		auto uiButtonNode = entityNode["UIButtonComponent"];
		if (uiButtonNode)
		{
			auto& uiButton = deserializedEntity.AddComponent<UIButtonComponent>();
			uiButton.Color = uiButtonNode["Color"].as<glm::vec4>(glm::vec4(0.16f, 0.17f, 0.20f, 1.0f));
			uiButton.HoverColor = uiButtonNode["HoverColor"].as<glm::vec4>(glm::vec4(0.22f, 0.23f, 0.27f, 1.0f));
			uiButton.PressedColor = uiButtonNode["PressedColor"].as<glm::vec4>(glm::vec4(0.11f, 0.12f, 0.14f, 1.0f));
			if (uiButtonNode["NormalTexturePath"])
			{
				std::string p = uiButtonNode["NormalTexturePath"].as<std::string>();
				std::filesystem::path r = ResolveTexturePath(p);
				if (!r.empty() && (std::filesystem::exists(r) || VFS::Exists(r)))
					uiButton.NormalTexture = Texture2D::Create(r.string(), TextureFilter::Linear);
				uiButton.NormalTexturePath = p;
			}
			if (uiButtonNode["HoverTexturePath"])
			{
				std::string p = uiButtonNode["HoverTexturePath"].as<std::string>();
				std::filesystem::path r = ResolveTexturePath(p);
				if (!r.empty() && (std::filesystem::exists(r) || VFS::Exists(r)))
					uiButton.HoverTexture = Texture2D::Create(r.string(), TextureFilter::Linear);
				uiButton.HoverTexturePath = p;
			}
			if (uiButtonNode["PressedTexturePath"])
			{
				std::string p = uiButtonNode["PressedTexturePath"].as<std::string>();
				std::filesystem::path r = ResolveTexturePath(p);
				if (!r.empty() && (std::filesystem::exists(r) || VFS::Exists(r)))
					uiButton.PressedTexture = Texture2D::Create(r.string(), TextureFilter::Linear);
				uiButton.PressedTexturePath = p;
			}
			uiButton.Label = uiButtonNode["Label"].as<std::string>("Button");
			uiButton.LabelSize = uiButtonNode["LabelSize"].as<float>(22.0f);
			uiButton.LabelColor = uiButtonNode["LabelColor"].as<glm::vec4>(glm::vec4(1.0f));
			if (uiButtonNode["OnClick"])
				uiButton.OnClick = uiButtonNode["OnClick"].as<std::string>("");
		}

		auto uiBarNode = entityNode["UIProgressBarComponent"];
		if (uiBarNode)
		{
			auto& uiBar = deserializedEntity.AddComponent<UIProgressBarComponent>();
			uiBar.Value = uiBarNode["Value"].as<float>(1.0f);
			uiBar.BackgroundColor = uiBarNode["BackgroundColor"].as<glm::vec4>(glm::vec4(0.08f, 0.09f, 0.11f, 0.85f));
			uiBar.FillColor = uiBarNode["FillColor"].as<glm::vec4>(glm::vec4(0.914f, 0.608f, 0.176f, 1.0f));
			uiBar.Padding = uiBarNode["Padding"].as<float>(2.0f);
		}

		auto tmNode = entityNode["TilemapComponent"];
		if (tmNode)
		{
			auto& tm = deserializedEntity.AddComponent<TilemapComponent>();
			tm.TexturePath = tmNode["TexturePath"].as<std::string>("");
			tm.TileSize = tmNode["TileSize"].as<int>(16);
			tm.Tint = tmNode["Tint"].as<glm::vec4>(glm::vec4(1.0f));
			if (tmNode["SortingLayer"])
				tm.SortingLayer = tmNode["SortingLayer"].as<int>(0);
			if (tmNode["SortingOrder"])
				tm.SortingOrder = tmNode["SortingOrder"].as<int>(0);
			if (tmNode["FilterMode"])
				tm.FilterMode = (TextureFilter)tmNode["FilterMode"].as<int>(0);

			if (!tm.TexturePath.empty())
			{
				std::filesystem::path resolved = ResolveTexturePath(tm.TexturePath);
				if (!resolved.empty() && (std::filesystem::exists(resolved) || VFS::Exists(resolved)))
				{
					tm.TilesetTexture = Texture2D::Create(resolved.string(), tm.FilterMode);
					tm.TexturePath = GetNormalizedAssetPath(resolved.string());
				}
			}

			if (tmNode["Tiles"])
			{
				for (auto cellNode : tmNode["Tiles"])
				{
					if (cellNode.IsSequence() && cellNode.size() == 3)
					{
						int x = cellNode[0].as<int>(0);
						int y = cellNode[1].as<int>(0);
						int idx = cellNode[2].as<int>(0);
						tm.Tiles[{ x, y }] = idx;
					}
				}
			}
		}

		auto tmcNode = entityNode["TilemapColliderComponent"];
		if (tmcNode)
		{
			auto& tmc = deserializedEntity.AddComponent<TilemapColliderComponent>();
			if (tmcNode["SolidTiles"])
				for (auto idxNode : tmcNode["SolidTiles"])
					tmc.SolidTileIndices.push_back(idxNode.as<int>(0));
			if (tmcNode["Friction"])
				tmc.Friction = tmcNode["Friction"].as<float>(0.6f);
			if (tmcNode["Restitution"])
				tmc.Restitution = tmcNode["Restitution"].as<float>(0.0f);
		}

		auto rigidbody2DComponent = entityNode["Rigidbody2DComponent"];
		if (rigidbody2DComponent)
		{
			auto& rb2d = deserializedEntity.AddComponent<Rigidbody2DComponent>();
			rb2d.Type = Rigidbody2DBodyTypeFromString(rigidbody2DComponent["BodyType"].as<std::string>());
			rb2d.FixedRotation = rigidbody2DComponent["FixedRotation"].as<bool>();
			if (rigidbody2DComponent["Mass"])
				rb2d.Mass = rigidbody2DComponent["Mass"].as<float>();
		}

		// This yaml-cpp fork: indexing a CONST node for a missing key returns a "zombie" whose
		// operator= throws InvalidNode - so never reassign into a lookup result. Select instead.
		YAML::Node boxCollider2DComponent = entityNode["BoxCollider2DComponent"];
		YAML::Node rectCollider2DComponent = entityNode["RectCollider2DComponent"]; // legacy alias
		const YAML::Node* boxColliderNode = boxCollider2DComponent ? &boxCollider2DComponent
			: (rectCollider2DComponent ? &rectCollider2DComponent : nullptr);

		if (boxColliderNode)
		{
			auto& bc2d = deserializedEntity.AddComponent<BoxCollider2DComponent>();
			bc2d.Offset = (*boxColliderNode)["Offset"].as<glm::vec2>();
			bc2d.Size = (*boxColliderNode)["Size"].as<glm::vec2>();
			bc2d.Density = (*boxColliderNode)["Density"].as<float>();
			bc2d.Friction = (*boxColliderNode)["Friction"].as<float>();
			bc2d.Restitution = (*boxColliderNode)["Restitution"].as<float>();
			bc2d.RestitutionThreshold = (*boxColliderNode)["RestitutionThreshold"].as<float>();
			bc2d.IsTrigger = (*boxColliderNode)["IsTrigger"] ? (*boxColliderNode)["IsTrigger"].as<bool>() : false;
		}

		auto circleCollider2DComponent = entityNode["CircleCollider2DComponent"];
		if (circleCollider2DComponent)
		{
			auto& cc2d = deserializedEntity.AddComponent<CircleCollider2DComponent>();
			cc2d.Offset = circleCollider2DComponent["Offset"].as<glm::vec2>();
			cc2d.Radius = circleCollider2DComponent["Radius"].as<float>();
			cc2d.Density = circleCollider2DComponent["Density"].as<float>();
			cc2d.Friction = circleCollider2DComponent["Friction"].as<float>();
			cc2d.Restitution = circleCollider2DComponent["Restitution"].as<float>();
			cc2d.RestitutionThreshold = circleCollider2DComponent["RestitutionThreshold"].as<float>();
			cc2d.IsTrigger = circleCollider2DComponent["IsTrigger"] ? circleCollider2DComponent["IsTrigger"].as<bool>() : false;
		}

		auto polygonCollider2DComponent = entityNode["PolygonCollider2DComponent"];
		if (polygonCollider2DComponent)
		{
			auto& pc2d = deserializedEntity.AddComponent<PolygonCollider2DComponent>();
			pc2d.Offset = polygonCollider2DComponent["Offset"].as<glm::vec2>();
			pc2d.Density = polygonCollider2DComponent["Density"].as<float>();
			pc2d.Friction = polygonCollider2DComponent["Friction"].as<float>();
			pc2d.Restitution = polygonCollider2DComponent["Restitution"].as<float>();
			pc2d.RestitutionThreshold = polygonCollider2DComponent["RestitutionThreshold"].as<float>();
			pc2d.IsTrigger = polygonCollider2DComponent["IsTrigger"] ? polygonCollider2DComponent["IsTrigger"].as<bool>() : false;
			auto vertices = polygonCollider2DComponent["Vertices"];
			if (vertices)
			{
				for (auto v : vertices)
					pc2d.Vertices.push_back(v.as<glm::vec2>());
			}
		}

		auto lifetimeComponent = entityNode["LifetimeComponent"];
		if (lifetimeComponent)
		{
			auto& lc = deserializedEntity.AddComponent<LifetimeComponent>();
			lc.Lifetime = lifetimeComponent["Lifetime"].as<float>();
			lc.RemainingTime = lc.Lifetime;
		}

		auto animatorComponent = entityNode["AnimatorComponent"];
		if (animatorComponent)
		{
			auto& animator = deserializedEntity.AddComponent<AnimatorComponent>();
			animator.CurrentClip = animatorComponent["CurrentClip"].as<std::string>("");
			if (animatorComponent["FramePivot"])
				animator.FramePivot = animatorComponent["FramePivot"].as<glm::vec2>(glm::vec2(0.5f, 0.0f));

			auto clips = animatorComponent["Clips"];
			if (clips)
			{
				for (auto clipNode : clips)
				{
					AnimationClip clip;
					clip.Name = clipNode["Name"].as<std::string>("Default");
					clip.TexturePath = clipNode["TexturePath"].as<std::string>("");
					clip.Columns = clipNode["Columns"].as<int>(1);
					clip.Rows = clipNode["Rows"].as<int>(1);
					clip.StartFrame = clipNode["StartFrame"].as<int>(0);
					clip.EndFrame = clipNode["EndFrame"].as<int>(0);
					clip.FPS = clipNode["FPS"].as<float>(12.0f);
					clip.Loop = clipNode["Loop"].as<bool>(true);

					auto kfPaths = clipNode["KeyframeImagePaths"];
					if (kfPaths)
					{
						for (auto kf : kfPaths)
							clip.KeyframeImagePaths.push_back(kf.as<std::string>());
					}

					if (!clip.TexturePath.empty())
					{
						std::filesystem::path resolved = ResolveTexturePath(clip.TexturePath);
						if (std::filesystem::exists(resolved))
							clip.Texture = Texture2D::Create(resolved.string());
					}
					clip.RefreshSubTextures();
					animator.Clips[clip.Name] = clip;
				}
			}
		}

		auto particleNode = entityNode["ParticleSystemComponent"];
		if (particleNode)
		{
			auto& ps = deserializedEntity.AddComponent<ParticleSystemComponent>();
			ps.Emitting = particleNode["Emitting"] ? particleNode["Emitting"].as<bool>(true) : true;
			ps.SpawnRate = particleNode["SpawnRate"].as<float>(24.0f);
			ps.LifetimeMin = particleNode["LifetimeMin"].as<float>(0.5f);
			ps.LifetimeMax = particleNode["LifetimeMax"].as<float>(1.5f);
			ps.SpeedMin = particleNode["SpeedMin"].as<float>(2.0f);
			ps.SpeedMax = particleNode["SpeedMax"].as<float>(5.0f);
			ps.DirectionAngleDeg = particleNode["DirectionAngleDeg"].as<float>(90.0f);
			ps.DirectionSpreadDeg = particleNode["DirectionSpreadDeg"].as<float>(360.0f);
			ps.EmissionRadius = particleNode["EmissionRadius"].as<float>(0.0f);
			ps.GravityY = particleNode["GravityY"].as<float>(-9.8f);
			ps.ColorStart = particleNode["ColorStart"].as<glm::vec4>(glm::vec4(1.0f));
			ps.ColorEnd = particleNode["ColorEnd"].as<glm::vec4>(glm::vec4(1.0f, 1.0f, 1.0f, 0.0f));
			ps.SizeStart = particleNode["SizeStart"].as<float>(0.35f);
			ps.SizeEnd = particleNode["SizeEnd"].as<float>(0.0f);
			ps.MaxParticles = particleNode["MaxParticles"].as<int>(512);
			ps.SortingLayer = particleNode["SortingLayer"].as<int>(0);
			ps.SortingOrder = particleNode["SortingOrder"].as<int>(0);
			if (particleNode["FilterMode"])
				ps.FilterMode = (TextureFilter)particleNode["FilterMode"].as<int>(1);
			if (particleNode["TexturePath"])
			{
				ps.TexturePath = particleNode["TexturePath"].as<std::string>("");
				if (!ps.TexturePath.empty())
				{
					std::filesystem::path resolved = ResolveTexturePath(ps.TexturePath);
					if (!resolved.empty() && (std::filesystem::exists(resolved) || VFS::Exists(resolved)))
						ps.Texture = Texture2D::Create(resolved.string(), ps.FilterMode);
				}
			}
		}

		auto scriptComponent = entityNode["ScriptComponent"];
		if (scriptComponent)
		{
			auto& sc = deserializedEntity.AddComponent<ScriptComponent>();
			if (scriptComponent["ClassName"])
				sc.ClassName = scriptComponent["ClassName"].as<std::string>();

			if (scriptComponent["ScriptPath"])
				sc.ScriptPaths.push_back(scriptComponent["ScriptPath"].as<std::string>());
			if (scriptComponent["ScriptPaths"])
			{
				for (auto pNode : scriptComponent["ScriptPaths"])
					sc.ScriptPaths.push_back(pNode.as<std::string>());
			}
			if (sc.ScriptPaths.empty() && !sc.ClassName.empty())
				sc.ScriptPaths.push_back(sc.ClassName);

			auto publicFields = scriptComponent["PublicFields"];
			if (publicFields)
			{
				for (auto fieldNode : publicFields)
				{
					ScriptField field;
					std::string scriptPath = fieldNode["Script"].as<std::string>();
					field.Name = fieldNode["Name"].as<std::string>();
					field.Type = (ScriptFieldType)fieldNode["Type"].as<int>();
					field.UserModified = fieldNode["UserModified"] ? fieldNode["UserModified"].as<bool>() : false;
					switch (field.Type)
					{
					case ScriptFieldType::Float:  field.FloatVal = fieldNode["Value"].as<float>();       break;
					case ScriptFieldType::Int:    field.IntVal = fieldNode["Value"].as<int>();         break;
					case ScriptFieldType::Bool:   field.BoolVal = fieldNode["Value"].as<bool>();        break;
					case ScriptFieldType::String: field.StringVal = fieldNode["Value"].as<std::string>(); break;
							case ScriptFieldType::Vec2:   field.FloatVal = fieldNode["Value"].as<float>(); field.FloatVal2 = fieldNode["Value2"].as<float>(); break;
					}
					sc.Fields[scriptPath].push_back(field);
				}
			}

		// Scene loads scrape script fields so the inspector picks up new or changed script fields;
		// prefab instances scrape through the engine's script load path instead.
		if (!isPrefab)
		{
			for (const auto& scriptPath : sc.ScriptPaths)
			{
				if (scriptPath.empty()) continue;

				std::filesystem::path fullPath = scriptPath;
				if (!std::filesystem::exists(fullPath))
					fullPath = std::filesystem::path("Assets") / scriptPath;
				if (!std::filesystem::exists(fullPath) && std::filesystem::exists("Assets"))
				{
					std::string searchName = std::filesystem::path(scriptPath).filename().string();
					if (searchName.find(".cs") == std::string::npos)
						searchName += ".cs";
					std::filesystem::path found = FindScriptAnywhere(scanCache, searchName);
					if (!found.empty())
						fullPath = found;
				}

				if (std::filesystem::exists(fullPath))
					CSharpScriptEngine::ScrapeFieldsFromScript(fullPath, scriptPath, sc);
			}
		}
		}
	}

	std::string SceneSerializer::SerializeEntityToString(Entity entity)
	{
		if (!entity)
			return {};

		// SerializeEntity emits its own top-level map ("Entity: <uuid>" + components) - do NOT
		// wrap it again: RestoreEntityFromSnapshot reads the id from the ROOT "Entity" key.
		YAML::Emitter out;
		SerializeEntity(out, entity);
		return std::string(out.c_str());
	}

	Entity SceneSerializer::RestoreEntityFromSnapshot(Scene* scene, const std::string& yaml)
	{
		if (!scene || yaml.empty())
			return {};

		YAML::Node node;
		try
		{
			node = YAML::Load(yaml);
		}
		catch (const YAML::Exception& e)
		{
			WF_CORE_ERROR("RestoreEntityFromSnapshot: bad snapshot: {0}", e.what());
			return {};
		}
		if (!node["Entity"])
			return {};

		uint64_t uuid = node["Entity"].as<uint64_t>(0);
		if (!uuid)
			return {};

		// Replace-in-place: kill the current incarnation, recreate with the same UUID.
		if (Entity existing = scene->GetEntityByUUID(uuid))
			scene->DestroyEntity(existing);

		std::string name = "Entity";
		if (auto tag = node["TagComponent"])
			name = tag["Tag"].as<std::string>("Entity");

		Entity restored = scene->CreateEntityWithUUID(uuid, name);
		ScriptScanCache scanCache;
		DeserializeEntityComponents(scene, restored, node, /*isPrefab=*/false, scanCache);

		// DestroyEntity removed this UUID from the parent's Children - re-link so the
		// restored entity shows (and serializes) at its old hierarchy position.
		if (restored.HasComponent<RelationshipComponent>())
		{
			uint64_t parentUUID = restored.GetComponent<RelationshipComponent>().Parent;
			if (parentUUID)
			{
				Entity parent = scene->GetEntityByUUID(parentUUID);
				if (parent && parent.HasComponent<RelationshipComponent>())
				{
					auto& children = parent.GetComponent<RelationshipComponent>().Children;
					if (std::find(children.begin(), children.end(), uuid) == children.end())
						children.push_back(uuid);
				}
			}
		}
		return restored;
	}

	Entity SceneSerializer::DeserializePrefabToEntity(Scene* scene, const std::string& filepath, float x, float y)
	{
		if (!scene) return {};

		std::string content = VFS::ReadFileAsString(filepath);
		if (content.empty())
		{
			WF_CORE_ERROR("Failed to load prefab file '{0}'", filepath);
			return {};
		}

		YAML::Node data;
		try
		{
			data = YAML::Load(content);
		}
		catch (const std::exception& e)
		{
			WF_CORE_ERROR("Failed to parse prefab file '{0}': {1}", filepath, e.what());
			return {};
		}

		// Prefab-internal UUID -> spawned Entity; hierarchy rebuilt through this table afterwards.
		std::unordered_map<uint64_t, Entity> spawned;
		Entity root{};

		// A malformed entry must not leak a half-built entity - destroy everything spawned on failure.
		try
		{
			auto entityNode = data["Entity"];
			if (!entityNode) return {};

			std::string name = "Entity";
			auto tagComponent = entityNode["TagComponent"];
			if (tagComponent)
				name = tagComponent["Tag"].as<std::string>();

			root = scene->CreateEntity(name);
			uint64_t rootUUID = entityNode["Entity"].as<uint64_t>(0);
			if (rootUUID)
				spawned[rootUUID] = root;

			DeserializePrefabComponents(scene, root, entityNode);

			if (x != 0.0f || y != 0.0f)
			{
				auto& tc = root.GetComponent<TransformComponent>();
				tc.Translation.x = x;
				tc.Translation.y = y;
			}

			// Spawn embedded descendants with fresh UUIDs.
			std::vector<std::pair<uint64_t, YAML::Node>> childNodes;
			auto extraEntities = data["Entities"];
			if (extraEntities)
			{
				for (auto en : extraEntities)
				{
					std::string childName = "Entity";
					auto childTag = en["TagComponent"];
					if (childTag)
						childName = childTag["Tag"].as<std::string>();

					Entity child = scene->CreateEntity(childName);
					uint64_t childUUID = en["Entity"].as<uint64_t>(0);
					if (childUUID)
					{
						spawned[childUUID] = child;
						childNodes.push_back({ childUUID, en });
					}
					DeserializePrefabComponents(scene, child, en);
				}
			}

			// Rebuild the hierarchy from remapped parents; UUIDs outside the prefab are dropped.
			for (auto& [childUUID, node] : childNodes)
			{
				auto relationship = node["RelationshipComponent"];
				if (!relationship)
					continue;
				uint64_t parentUUID = relationship["Parent"].as<uint64_t>(0);
				if (!parentUUID)
					continue;
				auto parentIt = spawned.find(parentUUID);
				if (parentIt == spawned.end())
					continue;
				scene->ParentEntity(spawned[childUUID], parentIt->second);
			}
		}
		catch (const std::exception& e)
		{
			WF_CORE_ERROR("Failed to deserialize prefab '{0}': {1}", filepath, e.what());
			for (auto& [uuid, ent] : spawned)
			{
				if (ent)
					scene->DestroyEntity(ent);
			}
			return {};
		}

		return root;
	}
}