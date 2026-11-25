#include "wfpch.h"
#include "ContentBrowserPanel.h"
#include "../EditorTheme.h"
#include "Waffle/Core/PlatformDetection.h"
#include "Waffle/Utils/PlatformUtils.h"
#include "Waffle/Scene/Scene.h"
#include "Waffle/Scene/Entity.h"
#include "Waffle/Scene/Components.h"
#include "Waffle/Scene/SceneSerializer.h"

#include <imgui/imgui.h>
#include <yaml-cpp/yaml.h>
#include <fstream>
#include <algorithm>
#include <cctype>
#include "Waffle/ImGui/ImGuiLayer.h"
#include <glm/glm.hpp>
#include <stb_image/stb_image.h>

namespace Waffle {

	std::filesystem::path g_AssetPath = "Assets";

	static std::string BrowserLowercase(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
	}

	static const char* BrowserAssetType(const std::string& extension, bool directory)
	{
		if (directory) return "Folder";
		if (extension == ".waffle") return "Scene";
		if (extension == ".prefab") return "Prefab";
		if (extension == ".png" || extension == ".jpg" || extension == ".jpeg") return "Texture";
		if (extension == ".cs" || extension == ".h" || extension == ".cpp") return "Script";
		if (extension == ".glsl") return "Shader";
		if (extension == ".wav" || extension == ".ogg" || extension == ".mp3") return "Audio";
		return "File";
	}

	// Template for Create > Shader: must match 2DQuadShader.glsl (vertex inputs, Camera UBO, u_Textures array).
	static const char* k_NewShaderTemplate = R"(//--------------------------
// - Waffle -
// - Custom Sprite Shader
// Drop this .glsl onto a sprite's texture slot (or set it in the Sprite
// Renderer properties) to render that sprite with this shader.
//--------------------------

#type vertex
#version 460 core

// Keep this vertex body as-is: Renderer2D feeds this exact layout.
layout (location = 0) in vec3 a_Position;
layout (location = 1) in vec4 a_Color;
layout (location = 2) in vec2 a_TexCoord;
layout (location = 3) in float a_TexIndex;
layout (location = 4) in vec2 a_TilingFactor;
layout (location = 5) in int a_EntityID;

layout(std140, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

layout(location = 0) out vec4 v_Color;
layout(location = 1) out vec2 v_TexCoord;
layout(location = 2) out flat float v_TexIndex;
layout(location = 3) out vec2 v_TilingFactor;
layout(location = 4) out flat int v_EntityID;

void main()
{
	v_Color = a_Color;
	v_TexCoord = a_TexCoord;
	v_TexIndex = a_TexIndex;
	v_TilingFactor = a_TilingFactor;
	v_EntityID = a_EntityID;
	gl_Position = u_ViewProjection * vec4(a_Position, 1.0);
}

#type fragment
#version 460 core

layout(location = 0) out vec4 o_Color;
layout(location = 1) out int o_EntityID;

layout(location = 0) in vec4 v_Color;
layout(location = 1) in vec2 v_TexCoord;
layout(location = 2) in flat float v_TexIndex;
layout(location = 3) in vec2 v_TilingFactor;
layout(location = 4) in flat int v_EntityID;

#ifndef WF_MAX_TEXTURE_SLOTS
#define WF_MAX_TEXTURE_SLOTS 32
#endif

layout(set = 1, binding = 0) uniform sampler2D u_Textures[WF_MAX_TEXTURE_SLOTS];

vec4 SampleTexture(int index, vec2 uv)
{
	// Dynamically-uniform indexing workaround: a compile-time switch over
	// the sampler array (same approach as the built-in quad shader).
	switch (index)
	{
		case 0:  return texture(u_Textures[0],  uv);
		case 1:  return texture(u_Textures[1],  uv);
		case 2:  return texture(u_Textures[2],  uv);
		case 3:  return texture(u_Textures[3],  uv);
		case 4:  return texture(u_Textures[4],  uv);
		case 5:  return texture(u_Textures[5],  uv);
		case 6:  return texture(u_Textures[6],  uv);
		case 7:  return texture(u_Textures[7],  uv);
		case 8:  return texture(u_Textures[8],  uv);
		case 9:  return texture(u_Textures[9],  uv);
		case 10: return texture(u_Textures[10], uv);
		case 11: return texture(u_Textures[11], uv);
		case 12: return texture(u_Textures[12], uv);
		case 13: return texture(u_Textures[13], uv);
		case 14: return texture(u_Textures[14], uv);
		case 15: return texture(u_Textures[15], uv);
		case 16: return texture(u_Textures[16], uv);
		case 17: return texture(u_Textures[17], uv);
		case 18: return texture(u_Textures[18], uv);
		case 19: return texture(u_Textures[19], uv);
		case 20: return texture(u_Textures[20], uv);
		case 21: return texture(u_Textures[21], uv);
		case 22: return texture(u_Textures[22], uv);
		case 23: return texture(u_Textures[23], uv);
		case 24: return texture(u_Textures[24], uv);
		case 25: return texture(u_Textures[25], uv);
		case 26: return texture(u_Textures[26], uv);
		case 27: return texture(u_Textures[27], uv);
		case 28: return texture(u_Textures[28], uv);
		case 29: return texture(u_Textures[29], uv);
		case 30: return texture(u_Textures[30], uv);
		case 31: return texture(u_Textures[31], uv);
	}
	return vec4(1.0, 0.0, 1.0, 1.0); // magenta = bad texture slot
}

void main()
{
	vec4 texColor = SampleTexture(int(v_TexIndex), v_TexCoord * v_TilingFactor);

	// YOUR SHADER CODE HERE - this is the plain sprite tint:
	o_Color = texColor * v_Color;
	if (o_Color.a == 0.0)
		discard;

	o_EntityID = v_EntityID;
}
)";

	ContentBrowserPanel::ContentBrowserPanel()
		: m_CurrentDirectory(g_AssetPath)
	{
		m_DirectoryIcon = Texture2D::Create("Resources/Icons/ContentBrowser/DirectoryIcon.png", TextureFilter::Linear);
		m_FileIcon = Texture2D::Create("Resources/Icons/ContentBrowser/FileIcon.png", TextureFilter::Linear);
		m_DirectoryHistory.push_back(m_CurrentDirectory);
	}

	void ContentBrowserPanel::SetAssetDirectory(const std::filesystem::path& path)
	{
		g_AssetPath = path.lexically_normal();
		m_CurrentDirectory = g_AssetPath;
		m_DirectoryHistory = { m_CurrentDirectory };
		m_HistoryIndex = 0;
		m_BrowserEntries.clear();
		m_BrowserEntriesDir.clear();
		m_SelectedItem.clear();
		m_SearchBuffer[0] = '\0';
		m_TypeFilter = 0;
		m_BrowserError.clear();
		m_OperationError.clear();
		m_ShowSpritesheetViewer = false;
		m_SpritesheetTexture = nullptr;
		m_SpritesheetSubTextures.clear();
		m_SpritesheetRegions.clear();
		m_SpritesheetGroups.clear();
		// Thumbnail cache is keyed by absolute path: clear on project switch or stale entries linger.
		m_TextureCache.clear();
	}

	bool ContentBrowserPanel::NavigateTo(const std::filesystem::path& path, bool addToHistory)
	{
		const auto destination = path.lexically_normal();
		std::error_code ec;
		const auto assetRoot = std::filesystem::weakly_canonical(g_AssetPath, ec);
		if (ec)
		{
			m_OperationError = "Cannot resolve the asset folder: " + ec.message();
			return false;
		}
		const auto resolvedDestination = std::filesystem::weakly_canonical(destination, ec);
		const auto relativeDestination = resolvedDestination.lexically_relative(assetRoot);
		if (ec || relativeDestination.empty() || relativeDestination.is_absolute()
			|| (!relativeDestination.empty() && *relativeDestination.begin() == ".."))
		{
			m_OperationError = "Choose a folder inside this project's Assets directory.";
			return false;
		}
		if (!std::filesystem::is_directory(destination, ec))
		{
			m_OperationError = "Cannot open folder: " + (ec ? ec.message() : "the folder no longer exists.");
			return false;
		}
		if (destination == m_CurrentDirectory)
			return true;
		if (addToHistory)
		{
			m_DirectoryHistory.resize(m_HistoryIndex + 1);
			m_DirectoryHistory.push_back(destination);
			m_HistoryIndex = m_DirectoryHistory.size() - 1;
		}
		m_CurrentDirectory = destination;
		m_BrowserEntriesDir.clear();
		m_SelectedItem.clear();
		m_OperationError.clear();
		return true;
	}

	void ContentBrowserPanel::RefreshEntries()
	{
		const auto now = std::chrono::steady_clock::now();
		if (m_BrowserEntriesDir == m_CurrentDirectory
			&& now - m_BrowserEntriesRefreshed < std::chrono::milliseconds(500))
			return;
		m_BrowserEntriesDir = m_CurrentDirectory;
		m_BrowserEntriesRefreshed = now;
		m_BrowserEntries.clear();
		m_BrowserError.clear();
		std::error_code ec;
		std::filesystem::directory_iterator iterator(m_CurrentDirectory, ec), end;
		if (ec)
		{
			m_BrowserError = "Cannot read this folder: " + ec.message();
			return;
		}
		while (iterator != end)
		{
			BrowserEntry entry;
			entry.Path = iterator->path();
			entry.Name = entry.Path.filename().string();
			entry.SearchName = BrowserLowercase(entry.Name);
			entry.Extension = BrowserLowercase(entry.Path.extension().string());
			entry.IsDirectory = iterator->is_directory(ec);
			if (!ec && !entry.Name.empty() && entry.Name.front() != '.'
				&& (entry.IsDirectory || (entry.Extension != ".wfp" && entry.Extension != ".wfk"
					&& entry.Extension != ".ini" && entry.Extension != ".log" && entry.Extension != ".yaml"
					&& entry.Extension != ".yml" && entry.Extension != ".spritesheet")))
				m_BrowserEntries.push_back(std::move(entry));
			ec.clear();
			iterator.increment(ec);
			if (ec)
			{
				m_BrowserError = "Some assets could not be read: " + ec.message();
				break;
			}
		}
		std::sort(m_BrowserEntries.begin(), m_BrowserEntries.end(), [](const BrowserEntry& a, const BrowserEntry& b)
		{
			if (a.IsDirectory != b.IsDirectory) return a.IsDirectory;
			if (a.SearchName != b.SearchName) return a.SearchName < b.SearchName;
			return a.Name < b.Name;
		});
	}

	void ContentBrowserPanel::SaveEntityAsPrefab(UUID entityID, const std::filesystem::path& directory)
	{
		if (!m_SceneContext) return;
		Entity entity = m_SceneContext->GetEntityByUUID(entityID);
		if (!entity) return;
		try
		{
			std::string name = entity.GetComponent<TagComponent>().Tag;
			if (name.empty()) name = "Entity";
			for (char& c : name)
				if (std::string("<>:\"/\\|?*").find(c) != std::string::npos || static_cast<unsigned char>(c) < 32) c = '_';
			auto path = directory / (name + ".prefab");
			int counter = 1;
			while (std::filesystem::exists(path))
				path = directory / (name + std::to_string(counter++) + ".prefab");
			if (!SceneSerializer::SerializeEntityToPrefab(entity, path.string()))
			{
				m_OperationError = "Cannot write the prefab to this folder.";
				return;
			}
			m_BrowserEntriesDir.clear();
			m_OperationError.clear();
			WF_CORE_INFO("Saved entity '{0}' to prefab '{1}'", name, path.string());
		}
		catch (const std::exception& error)
		{
			m_OperationError = "Cannot create prefab: " + std::string(error.what());
		}
	}

	// 1x1 solid-color thumbnail for color-only prefabs, cached per quantized RGBA.
	Ref<Texture2D> ContentBrowserPanel::GetColorSwatch(const glm::vec4& color)
	{
		char key[32];
		snprintf(key, sizeof(key), "color:%02X%02X%02X%02X",
			(int)(glm::clamp(color.r, 0.0f, 1.0f) * 255.0f),
			(int)(glm::clamp(color.g, 0.0f, 1.0f) * 255.0f),
			(int)(glm::clamp(color.b, 0.0f, 1.0f) * 255.0f),
			(int)(glm::clamp(color.a, 0.0f, 1.0f) * 255.0f));

		auto it = m_TextureCache.find(key);
		if (it != m_TextureCache.end())
			return it->second;

		Ref<Texture2D> tex = Texture2D::Create(1, 1);
		if (!tex)
			return nullptr;

		uint32_t rgba =
			((uint32_t)(glm::clamp(color.a, 0.0f, 1.0f) * 255.0f) << 24) |
			((uint32_t)(glm::clamp(color.b, 0.0f, 1.0f) * 255.0f) << 16) |
			((uint32_t)(glm::clamp(color.g, 0.0f, 1.0f) * 255.0f) << 8)  |
			(uint32_t)(glm::clamp(color.r, 0.0f, 1.0f) * 255.0f);
		tex->SetData(&rgba, sizeof(uint32_t));

		m_TextureCache[key] = tex;
		return tex;
	}

	// Prefab thumbnail: sprite texture tinted with renderer color (same as shader), stb-loaded, downsampled to <=128px; cached per (path, color), failures fall back to untinted texture or file icon.
	Ref<Texture2D> ContentBrowserPanel::GetTintedThumbnail(const std::filesystem::path& texturePath, const glm::vec4& color)
	{
		auto channelHex = [](float v) -> int
		{
			return (int)(glm::clamp(v, 0.0f, 1.0f) * 255.0f);
		};
		char colorKey[16];
		snprintf(colorKey, sizeof(colorKey), "%02X%02X%02X%02X",
			channelHex(color.r), channelHex(color.g), channelHex(color.b), channelHex(color.a));

		std::string key = texturePath.string() + "|" + colorKey;
		auto it = m_TextureCache.find(key);
		if (it != m_TextureCache.end())
			return it->second;

		Ref<Texture2D> result = nullptr;
		int w = 0, h = 0, channels = 0;
		stbi_uc* pixels = stbi_load(texturePath.string().c_str(), &w, &h, &channels, 4);
		if (pixels)
		{
			// Halve until the image fits 128px (odd sizes drop a pixel).
			int tw = w, th = h;
			while (tw > 128 || th > 128)
			{
				tw = (tw + 1) / 2;
				th = (th + 1) / 2;
			}

			std::vector<uint8_t> src(pixels, pixels + (size_t)w * h * 4);
			stbi_image_free(pixels);

			// Iterative 2x2 box downsample.
			int sw = w, sh = h;
			std::vector<uint8_t> dst;
			while (sw > tw || sh > th)
			{
				int dw = std::max(1, sw / 2), dh = std::max(1, sh / 2);
				dst.assign((size_t)dw * dh * 4, 0);
				for (int y = 0; y < dh; y++)
				{
					for (int x = 0; x < dw; x++)
					{
						for (int c = 0; c < 4; c++)
						{
							uint32_t sum = 0;
							int count = 0;
							for (int sy = 0; sy < 2; sy++)
							{
								int syy = std::min(y * 2 + sy, sh - 1);
								for (int sx = 0; sx < 2; sx++)
								{
									int sxx = std::min(x * 2 + sx, sw - 1);
									sum += src[(size_t)syy * sw * 4 + (size_t)sxx * 4 + c];
									count++;
								}
							}
							dst[(size_t)y * dw * 4 + (size_t)x * 4 + c] = (uint8_t)(sum / count);
						}
					}
				}
				src.swap(dst);
				sw = dw;
				sh = dh;
			}

			// Tint: rgb *= color.rgb, a *= color.a (sRGB multiply, same as the shader).
			for (size_t i = 0; i < src.size(); i += 4)
			{
				src[i + 0] = (uint8_t)(src[i + 0] * color.r);
				src[i + 1] = (uint8_t)(src[i + 1] * color.g);
				src[i + 2] = (uint8_t)(src[i + 2] * color.b);
				src[i + 3] = (uint8_t)(src[i + 3] * color.a);
			}

			result = Texture2D::Create((uint32_t)sw, (uint32_t)sh);
			if (result)
				result->SetData(src.data(), (uint32_t)src.size());
		}

		if (!result)
		{
			// Decode failed: fall back to the untinted GPU texture, then the file icon - failure is cached and never retried.
			result = Texture2D::Create(texturePath.string(), TextureFilter::Nearest);
			if (!result)
				result = m_FileIcon;
		}

		m_TextureCache[key] = result;
		return result;
	}

	void ContentBrowserPanel::OpenSpritesheetViewer(const std::filesystem::path& path)
	{
		m_SelectedSpritesheetPath = path;
		m_ShowSpritesheetViewer = false;
		m_SpritesheetSubTextures.clear();
		m_SpritesheetRegions.clear();
		m_SpritesheetGroups.clear();
		m_SpritesheetTexture = nullptr;
		try {
			YAML::Node data = YAML::LoadFile(path.string());
			std::string texName = data["Spritesheet"].as<std::string>("");

			std::filesystem::path fullTexPath = path.parent_path() / texName;
			if (!std::filesystem::exists(fullTexPath)) fullTexPath = g_AssetPath / texName;
			if (std::filesystem::exists(fullTexPath))
			{
				m_SpritesheetTexture = Texture2D::Create(fullTexPath.string(), TextureFilter::Nearest);
				if (!m_SpritesheetTexture || m_SpritesheetTexture->GetWidth() == 0 || m_SpritesheetTexture->GetHeight() == 0)
				{
					m_OperationError = "Cannot preview sprites: the texture could not be loaded.";
					return;
				}
				m_SpritesheetSubTextures.clear();
				m_SpritesheetRegions.clear();
				m_SpritesheetGroups.clear();
				m_SpritesheetTexAbsPath = std::filesystem::absolute(fullTexPath).string();

				// New named-region format (from Spritesheet Editor)
				if (data["Regions"] && data["Regions"].IsSequence())
				{
					const float texW = (float)m_SpritesheetTexture->GetWidth();
					const float texH = (float)m_SpritesheetTexture->GetHeight();
					for (auto regNode : data["Regions"])
					{
						SpritesheetRegionInfo info;
						info.Name = regNode["Name"].as<std::string>("Sprite");
						if (regNode["Min"].IsSequence() && regNode["Max"].IsSequence())
						{
							info.Min = { regNode["Min"][0].as<float>(0.0f), regNode["Min"][1].as<float>(0.0f) };
							info.Max = { regNode["Max"][0].as<float>(0.0f), regNode["Max"][1].as<float>(0.0f) };
						}
						if (regNode["Pivot"] && regNode["Pivot"].IsSequence())
							info.Pivot = { regNode["Pivot"][0].as<float>(-1.0f), regNode["Pivot"][1].as<float>(-1.0f) };
						m_SpritesheetRegions.push_back(info);

						// Build sub-texture from pixel rect (flip Y for OpenGL)
						glm::vec2 uvMin = { info.Min.x / texW, 1.0f - info.Max.y / texH };
						glm::vec2 uvMax = { info.Max.x / texW, 1.0f - info.Min.y / texH };
						auto sub = CreateRef<SubTexture2D>(m_SpritesheetTexture, uvMin, uvMax);
						if (sub) m_SpritesheetSubTextures.push_back(sub);
					}
				}
				else
				{
					// Legacy grid format
					m_SpritesheetCols = std::clamp(data["Columns"].as<int>(1), 1, 256);
					m_SpritesheetRows = std::clamp(data["Rows"].as<int>(1), 1, 256);
					float cellW = (float)m_SpritesheetTexture->GetWidth() / (float)m_SpritesheetCols;
					float cellH = (float)m_SpritesheetTexture->GetHeight() / (float)m_SpritesheetRows;
					int total = m_SpritesheetCols * m_SpritesheetRows;
					for (int i = 0; i < total; i++)
					{
						int col = i % m_SpritesheetCols;
						int row = m_SpritesheetRows - 1 - (i / m_SpritesheetCols);
						SpritesheetRegionInfo info;
						info.Name = "Sprite_" + std::to_string(i);
						info.Min = { (float)col * cellW, (float)(m_SpritesheetRows - 1 - row) * cellH };
						info.Max = { info.Min.x + cellW, info.Min.y + cellH };
						m_SpritesheetRegions.push_back(info);
						auto sub = SubTexture2D::CreateFromCoords(m_SpritesheetTexture, { (float)col, (float)row }, { cellW, cellH });
						if (sub) m_SpritesheetSubTextures.push_back(sub);
					}
				}

				// Named groups (animation clips) for the grouped viewer.
				if (data["Groups"] && data["Groups"].IsSequence())
				{
					for (auto groupNode : data["Groups"])
					{
						SpritesheetGroupInfo group;
						group.Name = groupNode["Name"].as<std::string>("Group");
						if (groupNode["Regions"] && groupNode["Regions"].IsSequence())
							for (auto idxNode : groupNode["Regions"])
								group.RegionIndices.push_back(idxNode.as<int>(-1));
						m_SpritesheetGroups.push_back(group);
					}
				}
			}
			else
				m_OperationError = "Cannot preview sprites: the referenced texture is missing.";
			m_ShowSpritesheetViewer = !m_SpritesheetSubTextures.empty();
		} catch (const std::exception& error) {
			m_OperationError = "Cannot preview sprites: " + std::string(error.what());
		}
	}

	void ContentBrowserPanel::OnImGuiRender()
	{
		if (!ImGui::Begin("Content Browser"))
		{
			ImGui::End();
			return;
		}

		const bool browserFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		const bool shortcutsAllowed = browserFocused && !ImGui::GetIO().WantTextInput
			&& !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
		if (browserFocused && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F))
			m_FocusSearch = true;

		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 5.0f));
		ImGui::BeginDisabled(m_HistoryIndex == 0);
		const bool back = UI::GhostButton("<##Back", ImVec2(28, 0));
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Back (Alt + Left)");
		if ((back || (shortcutsAllowed && ImGui::GetIO().KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)))
			&& m_HistoryIndex > 0 && NavigateTo(m_DirectoryHistory[m_HistoryIndex - 1], false)) --m_HistoryIndex;
		ImGui::SameLine(0, 4);
		ImGui::BeginDisabled(m_HistoryIndex + 1 >= m_DirectoryHistory.size());
		const bool forward = UI::GhostButton(">##Forward", ImVec2(28, 0));
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Forward (Alt + Right)");
		if ((forward || (shortcutsAllowed && ImGui::GetIO().KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow)))
			&& m_HistoryIndex + 1 < m_DirectoryHistory.size()
			&& NavigateTo(m_DirectoryHistory[m_HistoryIndex + 1], false)) ++m_HistoryIndex;
		ImGui::SameLine(0, 4);
		ImGui::BeginDisabled(m_CurrentDirectory == g_AssetPath);
		const bool up = UI::GhostButton("Up");
		ImGui::EndDisabled();
		if ((up || (shortcutsAllowed && ImGui::GetIO().KeyAlt && ImGui::IsKeyPressed(ImGuiKey_UpArrow)))
			&& m_CurrentDirectory != g_AssetPath) NavigateTo(m_CurrentDirectory.parent_path());
		ImGui::SameLine(0, 4);
		if (UI::GhostButton("Refresh") || (shortcutsAllowed && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_R)))
		{
			m_BrowserEntriesDir.clear();
			m_TextureCache.clear();
		}
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Refresh assets and thumbnails (Ctrl + R)");
		ImGui::SameLine(0, 8);
		if (UI::AccentButton("+ New")) ImGui::OpenPopup("AssetActions");

		// Every path segment is a button, including the project asset root.
		const auto relativeDirectory = m_CurrentDirectory.lexically_relative(g_AssetPath);
		auto breadcrumbPath = g_AssetPath;
		if (UI::GhostButton("Assets##AssetRoot")) NavigateTo(g_AssetPath);
		int breadcrumbID = 0;
		for (const auto& part : relativeDirectory)
		{
			if (part == "." || part.empty()) continue;
			breadcrumbPath /= part;
			ImGui::SameLine(0, 5);
			ImGui::TextDisabled("/");
			ImGui::SameLine(0, 5);
			ImGui::PushID(breadcrumbID++);
			if (UI::GhostButton(part.string().c_str())) NavigateTo(breadcrumbPath);
			ImGui::PopID();
		}

		const float width = ImGui::GetContentRegionAvail().x;
		const bool wideToolbar = width >= 460.0f;
		ImGui::SetNextItemWidth(wideToolbar ? width - 242.0f : -1.0f);
		if (m_FocusSearch)
		{
			ImGui::SetKeyboardFocusHere();
			m_FocusSearch = false;
		}
		if (ImGui::InputTextWithHint("##AssetSearch", "Search this folder... (Ctrl + F)", m_SearchBuffer, sizeof(m_SearchBuffer)))
			m_SelectedItem.clear();
		if (wideToolbar) ImGui::SameLine(0, 8);
		ImGui::SetNextItemWidth(wideToolbar ? 132.0f : std::max(90.0f, width - 110.0f));
		if (ImGui::Combo("##AssetType", &m_TypeFilter, "All assets\0Scenes\0Textures\0Prefabs\0Scripts\0Shaders\0Audio\0"))
			m_SelectedItem.clear();
		ImGui::SameLine(0, 8);
		ImGui::SetNextItemWidth(94.0f);
		ImGui::SliderFloat("##ThumbnailSize", &m_ThumbnailSize, 48.0f, 112.0f, "Size", ImGuiSliderFlags_NoInput);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Thumbnail size");
		ImGui::PopStyleVar();
		ImGui::Separator();

		RefreshEntries();
		if (!m_BrowserError.empty()) ImGui::TextWrapped("%s", m_BrowserError.c_str());
		if (!m_OperationError.empty())
		{
			ImGui::TextColored(UI::Theme::DangerHover, "%s", m_OperationError.c_str());
			if (UI::GhostButton("Dismiss##AssetError")) m_OperationError.clear();
		}

		const float thumbnailSize = m_ThumbnailSize;
		const float cellSize = thumbnailSize + 40.0f;
		const int columnCount = std::max(1, static_cast<int>(ImGui::GetContentRegionAvail().x / cellSize));
		const std::string search = BrowserLowercase(m_SearchBuffer);
		const char* typeFilters[] = { "", "Scene", "Texture", "Prefab", "Script", "Shader", "Audio" };
		uint32_t itemCount = 0;
		std::filesystem::path pendingNavigation;
		bool clickedAsset = false;
		bool openAssetActions = false;
		const bool hasSpriteViewer = m_ShowSpritesheetViewer && !m_SpritesheetSubTextures.empty() && m_SpritesheetTexture;
		const float availableHeight = ImGui::GetContentRegionAvail().y;
		const float footerHeight = ImGui::GetFrameHeightWithSpacing();
		const float viewerHeight = hasSpriteViewer ? std::min(m_SpritesheetShowSheet ? 395.0f : 205.0f,
			std::max(0.0f, availableHeight - footerHeight - 48.0f)) : 0.0f;
		const bool showSpriteViewer = hasSpriteViewer && viewerHeight > 55.0f;
		const float gridHeight = std::max(1.0f, availableHeight - (showSpriteViewer ? viewerHeight : 0.0f) - footerHeight);
		// Keep navigation and filters in view while large folders scroll.
		ImGui::BeginChild("##AssetScroll", ImVec2(0, gridHeight), false);
		ImGui::Columns(columnCount, "##AssetGrid", false);
		{
			for (const auto& directoryEntry : m_BrowserEntries)
			{
				const auto& path = directoryEntry.Path;
				const auto& ext = directoryEntry.Extension;
				const auto& filenameString = directoryEntry.Name;
				if (directoryEntry.SearchName.find(search) == std::string::npos) continue;
				// Folders stay visible during type filtering, so navigation remains available.
				if (!directoryEntry.IsDirectory && m_TypeFilter > 0
					&& std::string(BrowserAssetType(ext, false)) != typeFilters[m_TypeFilter]) continue;
				++itemCount;
				auto relativePath = path.lexically_relative(g_AssetPath);

				ImGui::PushID(filenameString.c_str());

				Ref<Texture2D> icon = directoryEntry.IsDirectory ? m_DirectoryIcon : m_FileIcon;
				const bool tileVisible = ImGui::IsRectVisible(ImVec2(std::max(24.0f, ImGui::GetColumnWidth() - 10.0f),
					thumbnailSize + ImGui::GetTextLineHeight() * 3.0f + 24.0f));
				if (!directoryEntry.IsDirectory && tileVisible)
				{
					if (ext == ".png" || ext == ".jpg" || ext == ".jpeg")
					{
						std::string pathStr = path.string();
						auto it = m_TextureCache.find(pathStr);
						if (it != m_TextureCache.end() && it->second)
						{
							icon = it->second;
						}
						else
						{
							// Always load thumbnails as Nearest - clear any stale Linear entry first
							m_TextureCache.erase(pathStr);
							Ref<Texture2D> loadedTex = Texture2D::Create(pathStr, TextureFilter::Nearest);
							m_TextureCache[pathStr] = loadedTex ? loadedTex : m_FileIcon;
							if (loadedTex)
							{
								icon = loadedTex;
							}
						}
					}
						else if (ext == ".prefab")
						{
							// Cache key includes the file's mtime: prefab thumbnails must refresh when the prefab is saved (editor or hand-edited).
							const std::string filePath = path.string();
							std::error_code mtimeEc;
							const std::string cacheKey = filePath + "|@" +
								std::to_string(std::filesystem::last_write_time(path, mtimeEc).time_since_epoch().count());
							auto it = m_TextureCache.find(cacheKey);
							if (it != m_TextureCache.end() && it->second)
							{
								icon = it->second;
							}
							else
							{
								try {
									YAML::Node data = YAML::LoadFile(filePath);
									auto entityNode = data["Entity"];
									auto spriteNode = entityNode ? entityNode["SpriteRendererComponent"] : YAML::Node();
									auto circleNode = entityNode ? entityNode["CircleRendererComponent"] : YAML::Node();

								// Colors are read field-by-field: the glm::vec4 YAML converters are local to SceneSerializer.cpp.
									auto readColorNode = [](const YAML::Node& n, glm::vec4& out) -> bool
									{
										if (n && n.IsSequence() && n.size() >= 4)
										{
											out = { n[0].as<float>(1.0f), n[1].as<float>(1.0f),
													n[2].as<float>(1.0f), n[3].as<float>(1.0f) };
											return true;
										}
										return false;
									};

								// 1. Sprite texture tinted with the sprite color - the same combination the renderer draws.
									glm::vec4 spriteColor(1.0f);
									readColorNode(spriteNode ? spriteNode["Color"] : YAML::Node(), spriteColor);

									if (spriteNode && spriteNode["TexturePath"])
									{
										std::string texRelPath = spriteNode["TexturePath"].as<std::string>();
										if (!texRelPath.empty())
										{
								// Resolve like the scene serializer does - stored paths may or may not carry the "Assets/" prefix.
											std::filesystem::path resolved = ResolveTexturePath(texRelPath);
											if (!resolved.empty() && std::filesystem::exists(resolved))
											{
												Ref<Texture2D> tinted = GetTintedThumbnail(resolved, spriteColor);
												if (tinted)
												{
													m_TextureCache[cacheKey] = tinted;
													icon = tinted;
												}
											}
										}
									}

									// 2. Color-only prefabs: sprite or circle color swatch.
									if (icon == m_FileIcon)
									{
										glm::vec4 color(1.0f);
										bool hasColor = readColorNode(spriteNode ? spriteNode["Color"] : YAML::Node(), color)
											|| readColorNode(circleNode ? circleNode["Color"] : YAML::Node(), color);
										if (hasColor)
										{
											Ref<Texture2D> swatch = GetColorSwatch(color);
											if (swatch)
											{
												m_TextureCache[cacheKey] = swatch;
												icon = swatch;
											}
										}
									}
								} catch (...) {}

								if (icon == m_FileIcon)
								{
								// Cache the "no thumbnail" result (the file icon) so prefabs without a sprite don't re-parse YAML every frame.
									m_TextureCache[cacheKey] = m_FileIcon;
								}
							}
						}
				}

				ImVec2 iconSize = { thumbnailSize, thumbnailSize };
				if (icon && icon != m_DirectoryIcon && icon != m_FileIcon && icon->GetHeight() > 0)
				{
					// Textures load with TextureFilter::Nearest already; the old per-frame SetFilter here stalled the whole Vulkan device.
					float aspect = (float)icon->GetWidth() / (float)icon->GetHeight();
					if (aspect > 0.0f)
					{
						if (aspect >= 1.0f)
							iconSize = ImVec2(thumbnailSize, thumbnailSize / aspect);
						else
							iconSize = ImVec2(thumbnailSize * aspect, thumbnailSize);
					}
				}

				const bool isSelected = (m_SelectedItem == path);
				ImGui::PushStyleColor(ImGuiCol_Button, isSelected ? UI::Theme::AccentWash : UI::Theme::Panel);
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, UI::Theme::PanelAlt);
				ImGui::PushStyleColor(ImGuiCol_ButtonActive, UI::Theme::AccentWash);
				ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
				const float tileWidth = std::max(24.0f, ImGui::GetColumnWidth() - 10.0f);
				const float tileHeight = thumbnailSize + ImGui::GetTextLineHeight() * 3.0f + 24.0f;
				ImGui::Button("##AssetCard", ImVec2(tileWidth, tileHeight));
				const bool cardHovered = ImGui::IsItemHovered();
				const bool cardClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
				const bool cardDoubleClicked = cardHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
				clickedAsset |= cardClicked;
				const ImVec2 cardMin = ImGui::GetItemRectMin();
				const ImVec2 cardMax = ImGui::GetItemRectMax();
				ImDrawList* dl = ImGui::GetWindowDrawList();
				if (isSelected)
					dl->AddRect(cardMin, cardMax, UI::Theme::ToU32(UI::Theme::Accent), 6.0f);
				const float imageScale = std::min(1.0f, std::max(1.0f, tileWidth - 16.0f) / std::max(1.0f, iconSize.x));
				iconSize.x *= imageScale;
				iconSize.y *= imageScale;
				const ImVec2 imageMin(cardMin.x + (tileWidth - iconSize.x) * 0.5f,
					cardMin.y + 8.0f + (thumbnailSize - iconSize.y) * 0.5f);
				// Preserve nearest-neighbor sampling for pixel art thumbnails.
				const bool isThumbnail = (icon && icon != m_DirectoryIcon && icon != m_FileIcon);
				if (isThumbnail && ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest)
					dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest, nullptr);
				if (icon)
					dl->AddImage((ImTextureID)icon->GetImGuiTextureId(), imageMin,
						ImVec2(imageMin.x + iconSize.x, imageMin.y + iconSize.y), { 0, 1 }, { 1, 0 });
				if (isThumbnail)
					dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
				const ImVec4 textClip(cardMin.x + 7, cardMin.y + thumbnailSize + 12, cardMax.x - 7,
					cardMin.y + thumbnailSize + 12 + ImGui::GetTextLineHeight() * 2);
				dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(textClip.x, textClip.y),
					UI::Theme::ToU32(UI::Theme::Text), filenameString.c_str(), nullptr,
					std::max(1.0f, tileWidth - 14.0f), &textClip);
				dl->AddText(ImVec2(cardMin.x + 7, cardMax.y - ImGui::GetTextLineHeight() - 5),
					UI::Theme::ToU32(UI::Theme::TextDim), BrowserAssetType(ext, directoryEntry.IsDirectory));
				ImGui::PopStyleVar();
				ImGui::PopStyleColor(3);
				if (cardHovered)
					ImGui::SetTooltip("%s\n%s\nDouble-click to open", filenameString.c_str(),
						BrowserAssetType(ext, directoryEntry.IsDirectory));

				// Drop entity onto item icon to create prefab
				if (ImGui::BeginDragDropTarget())
				{
					if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SCENE_HIERARCHY_ENTITY"))
					{
						if (payload->DataSize == sizeof(UUID))
							SaveEntityAsPrefab(*(const UUID*)payload->Data, directoryEntry.IsDirectory ? path : m_CurrentDirectory);
					}
					ImGui::EndDragDropTarget();
				}

				if (cardClicked)
				{
					m_SelectedItem = path;
				}

				if (ImGui::BeginDragDropSource())
				{
					// Path-native characters (wchar_t on Windows, char elsewhere).
					const PathChar* itemPath = relativePath.c_str();
					ImGui::SetDragDropPayload("CONTENT_BROWSER_ITEM", itemPath,
						(std::char_traits<PathChar>::length(itemPath) + 1) * sizeof(PathChar), ImGuiCond_Once);
					ImGui::TextUnformatted(filenameString.c_str());
					ImGui::EndDragDropSource();
				}

				// Right click context menu on individual item (File / Folder)
				if (ImGui::BeginPopupContextItem())
				{
					m_SelectedItem = path;
					if (ext == ".png" || ext == ".jpg" || ext == ".jpeg")
					{
						if (ImGui::MenuItem("Edit sprites...", nullptr, false, static_cast<bool>(m_OpenSpritesheetEditorCallback)))
						{
							if (m_OpenSpritesheetEditorCallback) m_OpenSpritesheetEditorCallback(path);
						}
						auto sheetPath = path;
						sheetPath.replace_extension(".spritesheet");
						std::error_code sheetEc;
						const bool hasSheet = std::filesystem::exists(sheetPath, sheetEc);
						if (ImGui::MenuItem("Slice into a grid...", nullptr, false, !hasSheet && !sheetEc))
						{
							m_ItemToSlice = path;
							m_ModalError.clear();
							m_OpenSliceModal = true;
						}
						ImGui::Separator();
					}
					if (ImGui::MenuItem("Reveal in file manager")) PlatformUtils::RevealInFileManager(path);
					if (ImGui::MenuItem("Rename", "F2"))
					{
						m_ItemToRename = path;
						memset(m_RenameItemBuffer, 0, sizeof(m_RenameItemBuffer));
						std::snprintf(m_RenameItemBuffer, sizeof(m_RenameItemBuffer), "%s", path.filename().string().c_str());
						m_ModalError.clear();
						m_OpenRenameModal = true;
					}
					if (ImGui::MenuItem("Delete", "Delete"))
					{
						m_ItemToDelete = path;
						m_ModalError.clear();
						m_OpenDeleteModal = true;
					}
					ImGui::EndPopup();
				}

				if (cardDoubleClicked)
				{
					if (directoryEntry.IsDirectory)
					{
						pendingNavigation = path;
					}
					else if (ext == ".waffle")
					{
						if (m_OpenSceneCallback)
							m_OpenSceneCallback(path);
					}
					else if (ext == ".prefab")
					{
						// Double-click opens the prefab edit view (hierarchy shows a Back button; saving writes the .prefab).
						if (m_OpenPrefabCallback)
							m_OpenPrefabCallback(path);
					}
					else if (ext == ".spritesheet")
					{
						OpenSpritesheetViewer(path);
					}
					else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg")
					{
						// Spritesheet data belongs to the texture: double-click opens its sprite viewer when metadata exists.
						std::filesystem::path sheetPath = path;
						sheetPath.replace_extension(".spritesheet");
						std::error_code ec;
						if (std::filesystem::exists(sheetPath, ec))
							OpenSpritesheetViewer(sheetPath);
					}
					else if (ext == ".cs" || ext == ".h" || ext == ".cpp" || ext == ".txt" || ext == ".glsl")
					{
						PlatformUtils::OpenFileInEditor(path.string());
					}
				}

				ImGui::NextColumn();

				ImGui::PopID();
			}
		}

		ImGui::Columns(1);

		if (!pendingNavigation.empty()) NavigateTo(pendingNavigation);
		if (itemCount == 0)
		{
			ImGui::Spacing();
			ImGui::TextColored(UI::Theme::TextDim, "%s", m_BrowserError.empty()
				? (search.empty() && m_TypeFilter == 0 ? "This folder is ready for your assets." : "No matching assets.")
				: "Assets are unavailable.");
			ImGui::TextDisabled("%s", search.empty() && m_TypeFilter == 0
				? "Use + New to create an asset, or drop an entity here to save a prefab."
				: "Try a different name or reset the filters.");
			if ((!search.empty() || m_TypeFilter != 0) && UI::GhostButton("Clear filters"))
			{
				m_SearchBuffer[0] = '\0';
				m_TypeFilter = 0;
			}
		}
		if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered())
		{
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !clickedAsset) m_SelectedItem.clear();
			openAssetActions = ImGui::IsMouseReleased(ImGuiMouseButton_Right);
		}
		const ImVec2 gridRemaining = ImGui::GetContentRegionAvail();
		ImGui::Dummy(ImVec2(std::max(1.0f, gridRemaining.x), std::max(1.0f, gridRemaining.y)));
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SCENE_HIERARCHY_ENTITY"))
			{
				if (payload->DataSize == sizeof(UUID))
				{
					std::error_code ec;
					const auto prefabDirectory = std::filesystem::is_directory(g_AssetPath / "Prefabs", ec)
						? g_AssetPath / "Prefabs" : m_CurrentDirectory;
					SaveEntityAsPrefab(*(const UUID*)payload->Data, prefabDirectory);
				}
			}
			ImGui::EndDragDropTarget();
		}
		ImGui::EndChild();
		ImGui::Spacing();
		ImGui::TextDisabled("%u of %zu assets", itemCount, m_BrowserEntries.size());
		if (!m_SelectedItem.empty())
		{
			ImGui::SameLine();
			ImGui::TextDisabled("|  %s", m_SelectedItem.filename().string().c_str());
		}

		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered()
			&& !clickedAsset && !ImGui::IsAnyItemHovered())
		{
			m_SelectedItem.clear();
		}

		if (!m_SelectedItem.empty() && shortcutsAllowed && ImGui::IsKeyPressed(ImGuiKey_Delete))
		{
			m_ItemToDelete = m_SelectedItem;
			m_ModalError.clear();
			m_OpenDeleteModal = true;
		}
		if (!m_SelectedItem.empty() && shortcutsAllowed && ImGui::IsKeyPressed(ImGuiKey_F2))
		{
			m_ItemToRename = m_SelectedItem;
			std::snprintf(m_RenameItemBuffer, sizeof(m_RenameItemBuffer), "%s", m_SelectedItem.filename().string().c_str());
			m_ModalError.clear();
			m_OpenRenameModal = true;
		}

		// Right-click on blank space in Content Browser
		if (openAssetActions) ImGui::OpenPopup("AssetActions");
		if (ImGui::BeginPopup("AssetActions"))
		{
			if (ImGui::BeginMenu("Create"))
			{
				try
				{
					if (ImGui::MenuItem("Folder"))
					{
						std::filesystem::path folderPath = m_CurrentDirectory / "NewFolder";
						int counter = 1;
						while (std::filesystem::exists(folderPath))
						{
							folderPath = m_CurrentDirectory / ("NewFolder" + std::to_string(counter++));
						}
						std::filesystem::create_directory(folderPath);
						m_BrowserEntriesDir.clear();
					}

					if (ImGui::MenuItem("Create Scene"))
					{
						std::filesystem::path scenePath = m_CurrentDirectory / "NewScene.waffle";
						int counter = 1;
						while (std::filesystem::exists(scenePath))
						{
							scenePath = m_CurrentDirectory / ("NewScene" + std::to_string(counter++) + ".waffle");
						}

						Ref<Scene> newScene = CreateRef<Scene>();
						newScene->SetName(scenePath.stem().string());
						SceneSerializer serializer(newScene);
						if (!serializer.Serialize(scenePath.string()))
							m_OperationError = "Cannot write the scene to this folder.";
						m_BrowserEntriesDir.clear();
					}

					if (ImGui::MenuItem("C# Script"))
					{
						std::filesystem::path scriptPath = m_CurrentDirectory / "NewScript.cs";
						int counter = 1;
						while (std::filesystem::exists(scriptPath))
						{
							scriptPath = m_CurrentDirectory / ("NewScript" + std::to_string(counter++) + ".cs");
						}

						// Engine resolves script classes by file stem - keep the class name in sync when renaming the file.
						std::string className = scriptPath.stem().string();
						std::ofstream scriptFile(scriptPath);
						scriptFile << "using Waffle;\n"
						           << "\n"
						           << "public class " << className << " : WaffleBehaviour\n"
						           << "{\n"
						           << "    void OnStart()\n"
						           << "    {\n"
						           << "        // Called when the script starts\n"
						           << "    }\n"
						           << "\n"
						           << "    void OnUpdate(float dt)\n"
						           << "    {\n"
						           << "        // Called every frame during gameplay\n"
						           << "    }\n"
						           << "\n"
						           << "    void OnDestroy()\n"
						           << "    {\n"
						           << "        // Called when the script is destroyed\n"
						           << "    }\n"
						           << "}\n";
						scriptFile.close();
						if (!scriptFile) m_OperationError = "Cannot write the script to this folder.";
						m_BrowserEntriesDir.clear();
					}

					if (ImGui::MenuItem("Shader"))
					{
						std::filesystem::path shaderPath = m_CurrentDirectory / "NewShader.glsl";
						int counter = 1;
						while (std::filesystem::exists(shaderPath))
						{
							shaderPath = m_CurrentDirectory / ("NewShader" + std::to_string(counter++) + ".glsl");
						}

						std::ofstream shaderFile(shaderPath);
						shaderFile << k_NewShaderTemplate;
						shaderFile.close();
						if (!shaderFile) m_OperationError = "Cannot write the shader to this folder.";
						else WF_CORE_INFO("Created shader '{0}'", shaderPath.filename().string());
						m_BrowserEntriesDir.clear();
					}
				}
				catch (const std::exception& error)
				{
					m_OperationError = "Cannot create asset: " + std::string(error.what());
				}
				ImGui::EndMenu();
			}
			if (ImGui::MenuItem("Import file..."))
			{
				const auto file = FileDialogs::OpenFile("Asset files\0*.png;*.jpg;*.jpeg;*.waffle;*.prefab;*.cs;*.glsl;*.wav;*.ogg;*.mp3;*.txt\0All files\0*.*\0");
				if (!file.empty())
				{
					std::error_code ec;
					const std::filesystem::path source(file);
					const auto destination = m_CurrentDirectory / source.filename();
					std::filesystem::copy_file(source, destination, std::filesystem::copy_options::none, ec);
					if (ec) m_OperationError = "Cannot import asset: " + ec.message();
					else
					{
						m_SelectedItem = destination;
						m_BrowserEntriesDir.clear();
						m_OperationError.clear();
					}
				}
			}
			ImGui::Separator();
			if (ImGui::MenuItem("Show folder in file manager")) PlatformUtils::RevealInFileManager(m_CurrentDirectory);
			ImGui::EndPopup();
		}

		// Modal Dialog: Delete Item Confirmation
		if (m_OpenDeleteModal)
		{
			ImGui::OpenPopup("Delete Confirmation");
			m_OpenDeleteModal = false;
		}

		if (ImGui::BeginPopupModal("Delete Confirmation", NULL, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Are you sure you want to delete '%s'?", m_ItemToDelete.filename().string().c_str());
			ImGui::TextDisabled("This action cannot be undone.");
			if (!m_ModalError.empty()) ImGui::TextColored(UI::Theme::DangerHover, "%s", m_ModalError.c_str());
			ImGui::Separator();

			if (UI::DangerButton("Delete", ImVec2(120, 0)))
			{
				std::error_code ec;
				std::filesystem::remove_all(m_ItemToDelete, ec);
				if (ec)
					m_ModalError = "Cannot delete this asset: " + ec.message();
				else
				{
					// Evict cached thumbnails under the deleted path.
					for (auto it = m_TextureCache.begin(); it != m_TextureCache.end(); )
					{
						if (it->first.rfind(m_ItemToDelete.string(), 0) == 0)
							it = m_TextureCache.erase(it);
						else
							++it;
					}
					if (m_SelectedItem == m_ItemToDelete) m_SelectedItem.clear();
					m_BrowserEntriesDir.clear();
					m_ItemToDelete.clear();
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(120, 0)))
			{
				m_ItemToDelete.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::SetItemDefaultFocus();
			ImGui::EndPopup();
		}

		// Modal Dialog: Rename Item
		if (m_OpenRenameModal)
		{
			ImGui::OpenPopup("Rename Item");
			m_OpenRenameModal = false;
		}

		if (ImGui::BeginPopupModal("Rename Item", NULL, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Enter new name:");
			if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
			const bool submitRename = ImGui::InputText("##NewItemName", m_RenameItemBuffer,
				sizeof(m_RenameItemBuffer), ImGuiInputTextFlags_EnterReturnsTrue);
			if (!m_ModalError.empty()) ImGui::TextColored(UI::Theme::DangerHover, "%s", m_ModalError.c_str());
			if (UI::AccentButton("Rename", ImVec2(120, 0)) || submitRename)
			{
				const std::string newName = m_RenameItemBuffer;
				m_ModalError.clear();
				const std::filesystem::path namePath(newName);
				if (newName.empty() || newName == "." || newName == ".." || namePath.has_parent_path()
					|| newName.find_first_of("<>:\"/\\|?*") != std::string::npos)
					m_ModalError = "Enter a valid file name without path separators.";
				else
				{
					std::filesystem::path newPath = m_ItemToRename.parent_path() / newName;
					std::error_code ec;
					const bool isDirectory = std::filesystem::is_directory(m_ItemToRename, ec);
					if (!isDirectory && !newPath.has_extension() && m_ItemToRename.has_extension())
						newPath += m_ItemToRename.extension();
					if (newPath != m_ItemToRename)
					{
						// Never silently destroy an existing file: MSVC's rename uses MOVEFILE_REPLACE_EXISTING.
						if (std::filesystem::exists(newPath, ec))
							m_ModalError = "An asset with that name already exists.";
						else if (ec)
							m_ModalError = "Cannot rename this asset: " + ec.message();
						else
						{
							std::filesystem::path oldPath = m_ItemToRename;
							std::filesystem::rename(m_ItemToRename, newPath, ec);
							if (ec)
								m_ModalError = "Cannot rename this asset: " + ec.message();
							else
							{
								// Move cached thumbnail to the new key.
								auto it = m_TextureCache.find(oldPath.string());
								if (it != m_TextureCache.end())
								{
									m_TextureCache[newPath.string()] = it->second;
									m_TextureCache.erase(it);
								}
								m_SelectedItem = newPath;
								m_BrowserEntriesDir.clear();

								if (oldPath.extension() == ".waffle" && m_SceneRenamedCallback)
								{
									m_SceneRenamedCallback(oldPath, newPath);
								}
							}
						}
					}
				}
				if (m_ModalError.empty())
				{
					m_ItemToRename.clear();
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::SetItemDefaultFocus();
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(120, 0)))
			{
				m_ItemToRename.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		// Modal Dialog: Create Spritesheet
		if (m_OpenSliceModal)
		{
			ImGui::OpenPopup("Create Spritesheet");
			m_OpenSliceModal = false;
		}

		if (ImGui::BeginPopupModal("Create Spritesheet", NULL, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Slicing image: %s", m_ItemToSlice.filename().string().c_str());
			ImGui::Separator();

			ImGui::DragInt("Columns (Grid Width)", &m_SliceColumns, 1.0f, 1, 64);
			ImGui::DragInt("Rows (Grid Height)", &m_SliceRows, 1.0f, 1, 64);
			if (!m_ModalError.empty()) ImGui::TextColored(UI::Theme::DangerHover, "%s", m_ModalError.c_str());

			ImGui::Spacing();
			if (ImGui::Button("Slice & Create Asset", ImVec2(180, 0)))
			{
				std::filesystem::path sheetYamlPath = m_ItemToSlice.parent_path() / (m_ItemToSlice.stem().string() + ".spritesheet");
				std::error_code ec;
				if (std::filesystem::exists(sheetYamlPath, ec))
					m_ModalError = "This texture already has sprite data. Use Edit sprites to change it.";
				else if (ec)
					m_ModalError = "Cannot create sprite data: " + ec.message();
				else
				{
					YAML::Emitter out;
					out << YAML::BeginMap;
					out << YAML::Key << "Spritesheet" << YAML::Value << m_ItemToSlice.filename().string();
					out << YAML::Key << "Columns" << YAML::Value << std::clamp(m_SliceColumns, 1, 64);
					out << YAML::Key << "Rows" << YAML::Value << std::clamp(m_SliceRows, 1, 64);
					out << YAML::EndMap;

					std::ofstream fout(sheetYamlPath);
					fout << out.c_str();
					fout.close();
					if (!fout) m_ModalError = "Cannot write sprite data to this folder.";
					else
					{
						WF_CORE_INFO("Saved spritesheet asset: {0}", sheetYamlPath.string());
						OpenSpritesheetViewer(sheetYamlPath);
						m_ItemToSlice.clear();
						ImGui::CloseCurrentPopup();
					}
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(100, 0)))
			{
				m_ItemToSlice.clear();
				ImGui::CloseCurrentPopup();
			}

			ImGui::EndPopup();
		}

		// SPRITESHEET SPRITE VIEWER (grouped filmstrip / sheet overlay)
		if (showSpriteViewer)
		{
			ImGui::Separator();

			ImGui::PushStyleColor(ImGuiCol_ChildBg, UI::Theme::Panel);
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4, 4));

			ImGui::Text("Sprites  -  %s  (%zu sprites, %zu groups)",
				m_SelectedSpritesheetPath.filename().string().c_str(),
				m_SpritesheetSubTextures.size(), m_SpritesheetGroups.size());
			ImGui::SameLine();
			if (ImGui::Button(m_SpritesheetShowSheet ? "Grid View" : "Sheet View", ImVec2(86.0f, 22.0f)))
				m_SpritesheetShowSheet = !m_SpritesheetShowSheet;
			ImGui::SameLine();
			if (ImGui::Button("Edit Sprites", ImVec2(92.0f, 22.0f)))
			{
				if (m_OpenSpritesheetEditorCallback)
					m_OpenSpritesheetEditorCallback(m_SelectedSpritesheetPath);
			}
			ImGui::SameLine();
			if (ImGui::Button("x##CloseViewer", ImVec2(22.0f, 22.0f)))
			{
				m_ShowSpritesheetViewer = false;
				m_SpritesheetSubTextures.clear();
				m_SpritesheetRegions.clear();
				m_SpritesheetGroups.clear();
				m_SpritesheetTexture = nullptr;
				m_SpritesheetTexAbsPath.clear();
			}

			ImGui::PopStyleVar();

			// Per-region group index (-1 = ungrouped).
			std::vector<int> regionGroup(m_SpritesheetRegions.size(), -1);
			for (int g = 0; g < (int)m_SpritesheetGroups.size(); g++)
				for (int idx : m_SpritesheetGroups[g].RegionIndices)
					if (idx >= 0 && idx < (int)regionGroup.size())
						regionGroup[idx] = g;

			auto GroupColor = [this](int g) -> ImU32
			{
				if (g < 0)
					return IM_COL32(160, 160, 160, 255);
				float hue = (float)(g * 47) / 360.0f;
				float r, gg, b;
				ImGui::ColorConvertHSVtoRGB(hue, 0.72f, 0.95f, r, gg, b);
				return IM_COL32((int)(r * 255), (int)(gg * 255), (int)(b * 255), 255);
			};

			if (m_SpritesheetShowSheet)
			{
				// Sheet view: the whole texture with grouped region rectangles drawn over it (no sprite names).
				ImGui::BeginChild("##SheetView", ImVec2(0, viewerHeight - 55.0f), true,
					ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

				ImDrawList* dl = ImGui::GetWindowDrawList();
				const float texW = (float)m_SpritesheetTexture->GetWidth();
				const float texH = (float)m_SpritesheetTexture->GetHeight();
				const float availX = ImGui::GetContentRegionAvail().x;
				const float scale = std::min(std::max(1.0f, availX - 16.0f) / texW,
					std::max(1.0f, ImGui::GetContentRegionAvail().y - 16.0f) / texH);
				const ImVec2 disp = { texW * scale, texH * scale };
				const ImVec2 tl = {
					ImGui::GetCursorScreenPos().x + (availX - disp.x) * 0.5f,
					ImGui::GetCursorScreenPos().y + 8.0f
				};

				ImGuiLayer::BeginTextureSamplerPassthrough(dl);
				dl->AddImage((ImTextureID)m_SpritesheetTexture->GetImGuiTextureId(),
					tl, { tl.x + disp.x, tl.y + disp.y }, ImVec2(0, 1), ImVec2(1, 0));
				ImGuiLayer::EndTextureSamplerPassthrough(dl);

				auto PixelToScreen = [&](const glm::vec2& px)
				{
					return ImVec2{ tl.x + (px.x / texW) * disp.x,
						tl.y + (px.y / texH) * disp.y };
				};

				for (int i = 0; i < (int)m_SpritesheetRegions.size(); i++)
				{
					const auto& reg = m_SpritesheetRegions[i];
					const ImU32 col = GroupColor(i < (int)regionGroup.size() ? regionGroup[i] : -1);
					const ImVec2 pMin = PixelToScreen(reg.Min);
					const ImVec2 pMax = PixelToScreen(reg.Max);
					dl->AddRectFilled(pMin, pMax, (col & 0x00FFFFFF) | (28u << 24));
					dl->AddRect(pMin, pMax, col, 0.0f, 0, 2.0f);

					// Group label on the first region of each group.
					const int g = i < (int)regionGroup.size() ? regionGroup[i] : -1;
					bool firstOfGroup = (g >= 0) && (m_SpritesheetGroups[g].RegionIndices.empty()
						|| m_SpritesheetGroups[g].RegionIndices.front() == i);
					if (firstOfGroup)
					{
						dl->AddRectFilled({ pMin.x, pMin.y - 15.0f }, { pMin.x + 12.0f, pMin.y - 3.0f }, col, 2.0f);
						dl->AddText({ pMin.x + 16.0f, pMin.y - 17.0f }, IM_COL32(235, 235, 235, 255),
							m_SpritesheetGroups[g].Name.c_str());
					}
				}

				ImGui::Dummy(ImVec2(0, disp.y + 16.0f));
				ImGui::EndChild();
			}
			else
			{
				// Grouped filmstrip: one labeled row per group, thumbnails only (names in tooltips); ungrouped sprites last.
				ImGui::BeginChild("##SpriteViewer", ImVec2(0, viewerHeight - 55.0f), true,
					ImGuiWindowFlags_HorizontalScrollbar);

				const float sprThumb = 64.0f;
				const std::string& texPathForPayload = m_SpritesheetTexAbsPath;

				auto drawRegionThumb = [&](int i)
				{
					const auto& sub = m_SpritesheetSubTextures[i];
					const auto& region = (i < (int)m_SpritesheetRegions.size()) ? m_SpritesheetRegions[i] : SpritesheetRegionInfo{};

					ImTextureID texID = (ImTextureID)m_SpritesheetTexture->GetImGuiTextureId();
					const glm::vec2* uvs = sub->GetTexCoords();

					ImVec2 dispSize = { sprThumb, sprThumb };
					float pw = region.Max.x - region.Min.x;
					float ph = region.Max.y - region.Min.y;
					if (pw > 0.0f && ph > 0.0f)
					{
						float asp = pw / ph;
						if (asp >= 1.0f)
							dispSize = { sprThumb, sprThumb / asp };
						else
							dispSize = { sprThumb * asp, sprThumb };
					}

					ImDrawList* dl = ImGui::GetWindowDrawList();
					ImGuiLayer::BeginTextureSamplerPassthrough(dl);

					ImGui::ImageButton("##SprBtn", texID, dispSize,
						ImVec2(uvs[3].x, uvs[3].y), ImVec2(uvs[1].x, uvs[1].y));

					ImGuiLayer::EndTextureSamplerPassthrough(dl);

					if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
					{
						char payloadBuf[1024];
						if (region.Pivot.x >= 0.0f && region.Pivot.y >= 0.0f)
							snprintf(payloadBuf, sizeof(payloadBuf), "%s|%.0f,%.0f,%.0f,%.0f|%.3f,%.3f",
								texPathForPayload.c_str(),
								region.Min.x, region.Min.y, region.Max.x, region.Max.y,
								region.Pivot.x, region.Pivot.y);
						else
							snprintf(payloadBuf, sizeof(payloadBuf), "%s|%.0f,%.0f,%.0f,%.0f",
								texPathForPayload.c_str(),
								region.Min.x, region.Min.y, region.Max.x, region.Max.y);
						ImGui::SetDragDropPayload("SPRITESHEET_FRAME_ITEM",
							payloadBuf, strlen(payloadBuf) + 1);

						ImGuiLayer::BeginTextureSamplerPassthrough(dl);
						ImGui::Image(texID, ImVec2(sprThumb, sprThumb),
							ImVec2(uvs[3].x, uvs[3].y), ImVec2(uvs[1].x, uvs[1].y));
						ImGuiLayer::EndTextureSamplerPassthrough(dl);

						ImGui::Text("%s", region.Name.c_str());
						ImGui::EndDragDropSource();
					}

					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s\n%.0f x %.0f px", region.Name.c_str(), pw, ph);
				};

				bool anyUngrouped = false;
				for (int i = 0; i < (int)m_SpritesheetRegions.size(); i++)
					if (i >= (int)regionGroup.size() || regionGroup[i] < 0) { anyUngrouped = true; break; }

				const int groupCount = (int)m_SpritesheetGroups.size() + (anyUngrouped ? 1 : 0);
				for (int g = 0; g < groupCount; g++)
				{
					const bool ungrouped = (g == (int)m_SpritesheetGroups.size());
					const std::string& groupName = ungrouped
						? std::string("Ungrouped") : m_SpritesheetGroups[g].Name;
					const std::vector<int>* indices = ungrouped
						? nullptr : &m_SpritesheetGroups[g].RegionIndices;

					ImGui::TextColored(UI::Theme::Accent, "%s", groupName.c_str());
					ImGui::SameLine(0.0f, 8.0f);

					int shown = 0;
					for (int i = 0; i < (int)m_SpritesheetRegions.size(); i++)
					{
						const bool inGroup = indices
							? std::find(indices->begin(), indices->end(), i) != indices->end()
							: (i >= (int)regionGroup.size() || regionGroup[i] < 0);
						if (!inGroup)
							continue;

						if (shown++ > 0)
							ImGui::SameLine(0.0f, 6.0f);
						ImGui::PushID(i);
						ImGui::BeginGroup();
						drawRegionThumb(i);
						ImGui::EndGroup();
						ImGui::PopID();
					}
					if (shown == 0)
						ImGui::TextDisabled(" (no sprites)");
				}

				ImGui::EndChild();
			}
			ImGui::PopStyleColor();
		}

		// Zero-size Dummy is never hoverable, so the old background drop target was unreachable dead code - use a real filler covering the remaining panel space.
		ImVec2 remaining = ImGui::GetContentRegionAvail();
		remaining.x = glm::max(remaining.x, 1.0f);
		remaining.y = glm::max(remaining.y, 1.0f);
		ImGui::Dummy(remaining);
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SCENE_HIERARCHY_ENTITY"))
			{
				if (payload->DataSize == sizeof(UUID))
				{
					std::error_code ec;
					const auto prefabDirectory = std::filesystem::is_directory(g_AssetPath / "Prefabs", ec)
						? g_AssetPath / "Prefabs" : m_CurrentDirectory;
					SaveEntityAsPrefab(*(const UUID*)payload->Data, prefabDirectory);
				}
			}
			ImGui::EndDragDropTarget();
		}

		ImGui::End();
	}
}
