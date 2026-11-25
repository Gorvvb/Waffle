#include "EditorLayer.h"
#include "ProjectExporter.h"
#include "EditorTheme.h"
#include "UndoManager.h"

#include "Waffle/Scene/SceneSerializer.h"
#include "Waffle/Project/RuntimeProjectConfig.h"
#include "Waffle/Utils/PlatformUtils.h"
#include "Waffle/Math/Math.h"

#include "Waffle/Scripting/CSharpScriptEngine.h"
#include "Waffle/Audio/AudioEngine.h"
#include "Waffle/Renderer/PostProcessing.h"
#include "Waffle/Renderer/Renderer.h"
#include "Waffle/Renderer/RendererAPI.h"
#include <Box2D/include/box2d/box2d.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>
#include <ImGuizmo.h>

#include <yaml-cpp/yaml.h>
#include <cstdio>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <functional>

namespace Waffle {

	extern std::filesystem::path g_AssetPath;

	namespace
	{
		struct ColliderFrame
		{
			glm::vec3 Position;
			float Rotation = 0.0f;
			float ExtX = 1.0f;
			float ExtY = 1.0f;
		};

		ColliderFrame GetColliderFrame(const glm::mat4& world)
		{
			glm::vec2 xCol(world[0].x, world[0].y);
			glm::vec2 yCol(world[1].x, world[1].y);

			ColliderFrame frame;
			frame.Position = glm::vec3(world[3]);
			frame.ExtX = glm::length(xCol);
			frame.ExtY = glm::length(yCol);

			float det2d = xCol.x * yCol.y - xCol.y * yCol.x;
			if (det2d < 0.0f)
				frame.Rotation = std::atan2(-yCol.x, yCol.y); // mirrored: rotation lives on the Y axis
			else
				frame.Rotation = std::atan2(xCol.y, xCol.x);
			return frame;
		}
	}

	// Forward-slash path relative to projectRoot when inside it, else the full path; used for paths written into project files.
	static std::string MakeProjectRelative(const std::filesystem::path& path, const std::filesystem::path& projectRoot)
	{
		std::error_code ec;
		if (!projectRoot.empty())
		{
			std::filesystem::path rel = std::filesystem::relative(path, projectRoot, ec);
			if (!ec && !rel.empty() && rel.native()[0] != '.')
			{
				std::string s = rel.string();
				for (char& c : s) { if (c == '\\') c = '/'; }
				return s;
			}
		}
		std::string s = path.string();
		for (char& c : s) { if (c == '\\') c = '/'; }
		return s;
	}

	// Inverse of MakeProjectRelative: resolves a stored relative path against projectRoot; absolute paths pass through.
	static std::filesystem::path ResolveFromProjectRoot(const std::string& stored, const std::filesystem::path& projectRoot)
	{
		std::filesystem::path p(stored);
		if (p.is_relative() && !projectRoot.empty())
			return projectRoot / p;
		return p;
	}

	EditorLayer::EditorLayer()
	{}

	// Lifecycle

	void EditorLayer::OnAttach()
	{
		WF_PROFILE_FUNCTION();

		UI::ApplyEditorTheme();

		// Route all spdlog and Lua script logs directly to in-editor ConsolePanel
		Log::SetLogCallback([](int level, const std::string& msg) {
			ConsoleMessage::Level lvl = ConsoleMessage::Level::Info;
			if (level <= 1) lvl = ConsoleMessage::Level::Trace; // trace / debug
			else if (level == 2) lvl = ConsoleMessage::Level::Info;
			else if (level == 3) lvl = ConsoleMessage::Level::Warn;
			else if (level == 4) lvl = ConsoleMessage::Level::Error;
			else if (level >= 5) lvl = ConsoleMessage::Level::Critical;

			ConsolePanel::AddMessage(lvl, msg);
		});

		// Framebuffer
		FramebufferSpecification fbSpec;
		fbSpec.Attachments = {
			FramebufferTextureFormat::RGBA8,
			FramebufferTextureFormat::RED_INTEGER,
			FramebufferTextureFormat::Depth
		};
		fbSpec.Width = 1280;
		fbSpec.Height = 720;
		m_Framebuffer = Framebuffer::Create(fbSpec);

		m_EditorScene = CreateRef<Scene>();
		m_ActiveScene = m_EditorScene;

		// Open project / scene from command line or default project
		auto commandLineArgs = Application::Get().GetSpecification().CommandLineArgs;
		if (commandLineArgs.Count > 1)
		{
			std::filesystem::path argPath(commandLineArgs[1]);
			if (std::filesystem::exists(argPath))
			{
				if (std::filesystem::is_directory(argPath))
					OpenProjectAtPath(argPath);
				else
					OpenScene(argPath.string());
			}
		}
		else
		{
			LoadEditorConfig();
		}

		m_EditorCamera = EditorCamera(30.0f, 1.778f, 0.1f, 1000.0f);
		Renderer2D::SetLineWidth(4.0f);
		m_SceneHierarchyPanel.SetContext(m_ActiveScene);
		m_ContentBrowserPanel.SetContext(m_ActiveScene);
		m_AnimationEditorPanel.SetContext(m_ActiveScene);

		m_ContentBrowserPanel.SetOpenSceneCallback(
			[this](const std::filesystem::path& path) { OpenScene(path); });

		m_ContentBrowserPanel.SetOpenPrefabCallback(
			[this](const std::filesystem::path& path) { OpenPrefabForEditing(path); });

		m_SceneHierarchyPanel.SetColliderEditHooks(
			[this](int target) { return IsEditingCollider(target); },
			[this](int target, bool active) { SetColliderEditMode(active, target); });

		// Lua Quit() during play stops the game, never the editor.
		CSharpScriptEngine::SetQuitHandler([this]
		{
			if (m_SceneState == SceneState::Play)
				OnSceneStop();
		});

		m_ContentBrowserPanel.SetOpenSpritesheetEditorCallback(
			[this](const std::filesystem::path& path)
			{
				m_ShowSpritesheetEditor = true;
				m_SpritesheetEditorPanel.Open(path);
			});

		m_ContentBrowserPanel.SetSceneRenamedCallback(
			[this](const std::filesystem::path& oldPath, const std::filesystem::path& newPath)
			{
				// Compare case-insensitively on Windows
				std::string oldAbs = std::filesystem::absolute(oldPath).string();
				std::string currAbs = !m_EditorScenePath.empty()
					? std::filesystem::absolute(m_EditorScenePath).string() : "";
				for (auto& c : oldAbs)  c = (char)tolower(c);
				for (auto& c : currAbs) c = (char)tolower(c);

				if (!currAbs.empty() && oldAbs == currAbs)
				{
					m_EditorScenePath = newPath;
					if (m_EditorScene)
					{
						m_EditorScene->SetName(newPath.stem().string());
						SerializeScene(m_EditorScene, newPath);
					}
					UpdateWindowTitle();
				}
				else
				{
					Ref<Scene> tempScene = CreateRef<Scene>();
					SceneSerializer serializer(tempScene);
					if (serializer.Deserialize(newPath.string()))
					{
						tempScene->SetName(newPath.stem().string());
						serializer.Serialize(newPath.string());
					}
				}
			});
	}

	void EditorLayer::OnDetach()
	{
		WF_PROFILE_FUNCTION();
		SaveEditorConfig();
	}

	// Update

	void EditorLayer::OnUpdate(Timestep ts)
	{
		WF_PROFILE_FUNCTION();

		m_fps = ts;
		UndoManager::SetEnabled(m_SceneState == SceneState::Edit);

		// Deferred prefab-scene release: safe between frames, before command buffer recording (m_PrefabScenePendingRelease).
		if (m_PrefabScenePendingRelease)
			m_PrefabScenePendingRelease = nullptr;

		// Resize framebuffer if viewport changed
		if (FramebufferSpecification spec = m_Framebuffer->GetSpecification();
			m_ViewportSize.x > 0.0f && m_ViewportSize.y > 0.0f &&
			(spec.Width != m_ViewportSize.x || spec.Height != m_ViewportSize.y))
		{
			m_Framebuffer->Resize((uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y);
			m_EditorCamera.SetViewportSize(m_ViewportSize.x, m_ViewportSize.y);
			m_ActiveScene->OnViewportResize((uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y);
		}

		// Camera update (editor mode only)
		if (m_SceneState == SceneState::Edit)
		{
			m_EditorCamera.OnUpdate(ts, m_ViewportHovered && !ImGui::GetIO().WantTextInput);
		}

		// Background script compile finished? Enter play.
		if (m_PendingPlayAfterCompile)
		{
			int compileStatus = CSharpScriptEngine::PollAsyncCompile();
			if (compileStatus >= 0)
			{
				m_PendingPlayAfterCompile = false;
				if (compileStatus == 1)
					StartPlay();
				// compileStatus == 0: stay in edit mode - the compile error is in the console.
			}
		}

		m_AnimationEditorPanel.SetSelectedEntity(m_SceneHierarchyPanel.GetSelectedEntity());

		// Clear
		Renderer2D::ResetStats();

		glm::vec4 clearColor = { 0.18f, 0.18f, 0.19f, 1.0f };
		if (Entity primaryCam = m_ActiveScene->GetPrimaryCameraEntity())
			clearColor = primaryCam.GetComponent<CameraComponent>().BackgroundColor;

		CommandBuffer* cmd = Renderer::GetCommandBuffer();
		cmd->SetClearColor(clearColor);
		cmd->BeginRenderPass(m_Framebuffer);
		m_Framebuffer->ClearAttachment(1, -1);

		// Scene update
		switch (m_SceneState)
		{
		case SceneState::Edit:
			m_ActiveScene->OnUpdateEditor(ts, m_EditorCamera);
			// Unity-style OnDrawGizmos: scripts queue gizmos while editing.
			CSharpScriptEngine::OnEditorGizmos(m_ActiveScene.get());
			break;

		case SceneState::Play:
		{
			int pending = m_ActiveScene->OnUpdateRuntime(ts);
			if (pending != -1)
			{
				if (pending >= 0 && pending < (int)m_SceneList.size())
				{
					m_ActiveScene->OnRuntimeStop();

					Ref<Scene> nextScene = CreateRef<Scene>();
					SceneSerializer serializer(nextScene);
					if (serializer.Deserialize(m_SceneList[pending].string()))
					{
						CSharpScriptEngine::SetCurrentSceneIndex(pending);
						nextScene->SetName(m_SceneList[pending].stem().string());

						m_ActiveScene = Scene::Copy(nextScene);
						m_ActiveScene->SetGravity(m_ProjectGravity);
						m_ActiveScene->OnViewportResize(
							(uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y);
						m_ActiveScene->OnRuntimeStart();
						m_SceneHierarchyPanel.SetContext(m_ActiveScene);
						m_ContentBrowserPanel.SetContext(m_ActiveScene);
					}
					else
					{
						OnSceneStop();
					}
				}
				else
				{
					WF_CORE_WARN("ChangeScene: index {0} out of range (count: {1})",
						pending, m_SceneList.size());
					OnSceneStop();
				}
			}
			break;
		}
		}

		// Deferred Lua Quit(): stop play after the frame completes, never inside the click callback (registry corruption).
		if (m_SceneState == SceneState::Play && CSharpScriptEngine::IsQuitRequested())
		{
			CSharpScriptEngine::ClearQuitRequest();
			OnSceneStop();
		}

		OnOverlayRender();
		Renderer::GetCommandBuffer()->EndRenderPass();
	}

	// Unprojects an ImGui mouse pos onto the z=0 plane via a near->far ray; fixed-NDC projection breaks with perspective (near-clip sliver).
	static bool ScreenToWorldEditor(const EditorCamera& camera,
		const ImVec2& vpMin, const ImVec2& vpMax, const ImVec2& mouse, glm::vec2& out, float planeZ = 0.0f)
	{
		if (vpMax.x <= vpMin.x || vpMax.y <= vpMin.y)
			return false;
		float nx = ((mouse.x - vpMin.x) / (vpMax.x - vpMin.x)) * 2.0f - 1.0f;
		float ny = 1.0f - ((mouse.y - vpMin.y) / (vpMax.y - vpMin.y)) * 2.0f;

		glm::mat4 inv = glm::inverse(camera.GetProjection() * camera.GetViewMatrix());

		glm::vec4 nearH = inv * glm::vec4(nx, ny, -1.0f, 1.0f);
		glm::vec4 farH = inv * glm::vec4(nx, ny, 1.0f, 1.0f);
		if (nearH.w == 0.0f || farH.w == 0.0f)
			return false;
		glm::vec3 nearP = glm::vec3(nearH) / nearH.w;
		glm::vec3 farP = glm::vec3(farH) / farH.w;
		glm::vec3 dir = farP - nearP;
		if (std::abs(dir.z) < 1e-6f)
			return false; // ray parallel to the z=0 plane

		float t = (planeZ - nearP.z) / dir.z;
		glm::vec3 hit = nearP + dir * t;
		out = { hit.x, hit.y };
		return true;
	}

	// ImGui
	void EditorLayer::OnImGuiRender()
	{
		// DockSpace setup
		static bool        dockSpaceOpen = true;
		static bool        opt_fullscreen = true;
		static bool        opt_padding = false;
		static ImGuiDockNodeFlags dockspace_flags = ImGuiDockNodeFlags_None;

		ImGuiWindowFlags window_flags =
			ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

		if (opt_fullscreen)
		{
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(viewport->WorkPos);
			ImGui::SetNextWindowSize(viewport->WorkSize);
			ImGui::SetNextWindowViewport(viewport->ID);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
			window_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse
				| ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
				| ImGuiWindowFlags_NoBringToFrontOnFocus
				| ImGuiWindowFlags_NoNavFocus;
		}
		else
		{
			dockspace_flags &= ~ImGuiDockNodeFlags_PassthruCentralNode;
		}

		if (dockspace_flags & ImGuiDockNodeFlags_PassthruCentralNode)
			window_flags |= ImGuiWindowFlags_NoBackground;

		if (!opt_padding)
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::Begin("Waffle DockSpace", &dockSpaceOpen, window_flags);
		if (!opt_padding)
			ImGui::PopStyleVar();
		if (opt_fullscreen)
			ImGui::PopStyleVar(2);
		HandleShortcuts();

		// Menu bar
		if (ImGui::BeginMenuBar())
		{
			if (ImGui::BeginMenu("File"))
			{
				if (ImGui::MenuItem("New Project..."))   NewProject();
				if (ImGui::MenuItem("Open Project..."))  OpenProject();
				ImGui::Separator();
				if (ImGui::MenuItem("New Scene", "Ctrl+N"))       NewScene();
				if (ImGui::MenuItem("Open Scene...", "Ctrl+O"))    OpenScene();
				if (ImGui::MenuItem("Save Scene", "Ctrl+S"))       SaveScene();
				if (ImGui::MenuItem("Save As...", "Ctrl+Shift+S", false, !m_InPrefabEditMode)) SaveSceneAs();
				ImGui::Separator();
				if (ImGui::MenuItem("Exit")) Application::Get().Close();
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Edit"))
			{
				const bool editing = m_SceneState == SceneState::Edit;
				if (ImGui::MenuItem("Undo", "Ctrl+Z", false, editing && UndoManager::CanUndo())) ApplyHistory(false);
				if (ImGui::MenuItem("Redo", "Ctrl+Shift+Z", false, editing && UndoManager::CanRedo())) ApplyHistory(true);
				ImGui::Separator();
				if (ImGui::MenuItem("Duplicate Entity", "Ctrl+D", false, editing && (bool)m_SceneHierarchyPanel.GetSelectedEntity())) OnDuplicateEntity();
				if (ImGui::MenuItem("Frame Selection", "F", false, editing && (bool)m_SceneHierarchyPanel.GetSelectedEntity())) FocusSelection();
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Project"))
			{
				if (ImGui::MenuItem("Project Settings"))
					m_ShowProjectTab = true;
				if (ImGui::MenuItem("Set Current as Default Template"))
					SetCurrentProjectAsDefaultTemplate();
				ImGui::Separator();
				if (ImGui::MenuItem("Export..."))
				{
					PrepareExport();
					m_ShowExportModal = true;
				}
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("View"))
			{
				ImGui::MenuItem("Settings", nullptr, &m_ShowSettingsPanel);
				ImGui::MenuItem("Tile Palette", nullptr, &m_ShowTilePalette);
				ImGui::MenuItem("Show Selection Outline", nullptr, &m_ShowSelectionOutline);
				ImGui::MenuItem("Use Component Colors", nullptr, &m_UseComponentSelectionColor);
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Window"))
			{
				if (ImGui::MenuItem("Command Palette", "Ctrl+Shift+P")) m_ShowCommandPalette = true;
				ImGui::Separator();
				ImGui::MenuItem("Statistics", nullptr, &m_ShowStats);
				ImGui::MenuItem("Settings", nullptr, &m_ShowSettingsPanel);
				ImGui::MenuItem("AI Debugger", nullptr, &m_ShowAIDebugger);
				ImGui::MenuItem("Animation Editor", nullptr, &m_ShowAnimationEditor);
				ImGui::MenuItem("Spritesheet Editor", nullptr, &m_ShowSpritesheetEditor);
				ImGui::Separator();
				if (ImGui::MenuItem("Reset Workspace Layout")) m_ResetLayout = true;
				ImGui::EndMenu();
			}

			ImGui::EndMenuBar();
		}

		UI_WorkspaceToolbar();
		const ImVec2 dockSize(0, std::max(1.0f, ImGui::GetContentRegionAvail().y - 28.0f - ImGui::GetStyle().ItemSpacing.y));
		const ImGuiID dockspaceID = ImGui::GetID("WaffleWorkspaceV2");
		if (m_ResetLayout || !ImGui::DockBuilderGetNode(dockspaceID))
		{
			ResetWorkspaceLayout(dockspaceID, ImVec2(ImGui::GetContentRegionAvail().x, dockSize.y));
			m_ResetLayout = false;
		}
		ImGui::DockSpace(dockspaceID, dockSize, dockspace_flags);
		UI_Statusbar();
		UI_CommandPalette();

		// New Project modal
		if (m_ShowNewProjectModal)
		{
			ImGui::OpenPopup("New Project");
			m_ShowNewProjectModal = false;
		}

		if (ImGui::BeginPopupModal("New Project", NULL,
			ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Enter Project Name:");
			ImGui::InputText("##ProjectNameInput",
				m_ProjectNameBuffer, sizeof(m_ProjectNameBuffer));

			if (ImGui::Button("Create Project", ImVec2(140, 0)) ||
				ImGui::IsKeyPressed(ImGuiKey_Enter))
			{
				std::string projName = m_ProjectNameBuffer;
				if (projName.empty()) projName = "NewProject";
				CreateProject(projName);
				ImGui::CloseCurrentPopup();
			}
			ImGui::SetItemDefaultFocus();
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(120, 0)))
				ImGui::CloseCurrentPopup();

			ImGui::EndPopup();
		}

		// Project Settings window
		UI_ProjectSettings();

		if (m_ShowAIDebugger)
			UI_AIDebugger();

		if (m_ShowAnimationEditor)
			m_AnimationEditorPanel.OnImGuiRender();

		if (m_ShowSpritesheetEditor)
			m_SpritesheetEditorPanel.OnImGuiRender();

		if (m_ShowTilePalette)
			UI_TilePalette();

		// Export modal
		UI_ExportModal();

		// Stats
		if (m_ShowStats)
		{
		ImGui::Begin("Stats", &m_ShowStats);
		{
			float frameTimeMs = m_fps * 1000.0f;
			float fps = m_fps > 0.0f ? 1.0f / m_fps : 0.0f;

			// FPS tinted green when smooth, amber below 50.
			ImVec4 fpsTint = (fps >= 50.0f) ? UI::Theme::Success : UI::Theme::Accent;
			ImGui::TextColored(fpsTint, "%.1f FPS", fps);
			ImGui::SameLine(0.0f, 8.0f);
			ImGui::TextColored(UI::Theme::TextFaint, "%.2f ms", frameTimeMs);

			UI::SectionLabel("SELECTION");
			std::string hovName = "None";
			if (m_HoveredEntity && m_HoveredEntity.HasComponent<TagComponent>())
				hovName = m_HoveredEntity.GetComponent<TagComponent>().Tag;
			ImGui::TextColored(UI::Theme::Text, "%s", hovName.c_str());

			UI::SectionLabel("RENDERER");
			const char* currentBackend = Renderer::GetAPI() == RendererAPI::API::OpenGL ? "OpenGL" : "Vulkan";
			ImGui::Text("Backend      %s", currentBackend);

			// Switching saves everything and relaunches the editor with the other backend
			// (picking the current backend is a no-op). Blocked during play mode.
			if (m_SceneState == SceneState::Edit && ImGui::BeginCombo("Switch Backend", currentBackend))
			{
				for (const char* candidate : { "Vulkan", "OpenGL" })
				{
					bool isCurrent = (std::strcmp(candidate, currentBackend) == 0);
					if (ImGui::Selectable(candidate, isCurrent) && !isCurrent)
						SwitchRenderBackend(candidate);
				}
				ImGui::EndCombo();
			}

			auto stats = Renderer2D::GetStats();
			ImGui::PushStyleColor(ImGuiCol_Text, UI::Theme::TextDim);
			ImGui::Text("Draw calls   %d", stats.DrawCalls);
			ImGui::Text("Quads        %d", stats.QuadCount);
			ImGui::Text("Culled       %d", stats.CulledQuadCount);
			ImGui::Text("Vertices     %d", stats.GetTotalVertexCount());
			ImGui::Text("Indices      %d", stats.GetTotalIndexCount());
			ImGui::PopStyleColor();
		}
		ImGui::End();
		}

		m_SceneHierarchyPanel.OnImGuiRender();
		m_ContentBrowserPanel.OnImGuiRender();
		m_ConsolePanel.OnImGuiRender();

		UI_SettingsPanel();

		// Viewport
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0, 0 });
		m_ViewportHovered = m_ViewportFocused = false;
		Application::Get().GetImGuiLayer()->BlockEvents(true);
		if (ImGui::Begin("Viewport"))
		{
			// Tool controls occupy their own row, so clicking them never picks a scene entity.
			UI_GizmoToolbar();
			ImVec2 mousePos = ImGui::GetMousePos();
			ImVec2 cursorScreenPos = ImGui::GetCursorScreenPos();
			ImVec2 viewportSize = ImGui::GetContentRegionAvail();

			if (viewportSize.x >= 1.0f && viewportSize.y >= 1.0f)
			{
			m_ViewportSize = { viewportSize.x, viewportSize.y };

			m_ViewportBounds[0] = { cursorScreenPos.x, cursorScreenPos.y };
			m_ViewportBounds[1] = { cursorScreenPos.x + m_ViewportSize.x, cursorScreenPos.y + m_ViewportSize.y };

			ImVec2 hostOrigin = ImGui::GetMainViewport()->Pos;
			CSharpScriptEngine::SetGameViewport(
				{ m_ViewportBounds[0].x - hostOrigin.x, m_ViewportBounds[0].y - hostOrigin.y },
				{ m_ViewportBounds[1].x - m_ViewportBounds[0].x,
				  m_ViewportBounds[1].y - m_ViewportBounds[0].y });

			m_ViewportFocused = ImGui::IsWindowFocused();
			m_ViewportHovered = ImGui::IsWindowHovered() &&
				mousePos.x >= m_ViewportBounds[0].x && mousePos.y >= m_ViewportBounds[0].y &&
				mousePos.x < m_ViewportBounds[1].x && mousePos.y < m_ViewportBounds[1].y;
			Application::Get().GetImGuiLayer()->BlockEvents(!m_ViewportHovered);

			// Live local viewport entity picking
			float mx = mousePos.x - cursorScreenPos.x;
			float my = mousePos.y - cursorScreenPos.y;

			if (mx >= 0.0f && mx < viewportSize.x && my >= 0.0f && my < viewportSize.y && m_ViewportHovered)
			{
				float normalizedX = mx / viewportSize.x;
				float normalizedY = (viewportSize.y - my) / viewportSize.y;

				const auto& spec = m_Framebuffer->GetSpecification();
				int pixelX = (int)(normalizedX * (float)spec.Width);
				int pixelY = (int)(normalizedY * (float)spec.Height);

				if (pixelX >= 0 && pixelX < (int)spec.Width && pixelY >= 0 && pixelY < (int)spec.Height)
				{
					int pixelData = m_Framebuffer->ReadPixel(1, pixelX, pixelY);
					if (pixelData != -1 && m_ActiveScene->IsEntityValid((entt::entity)pixelData))
						m_HoveredEntity = Entity((entt::entity)pixelData, m_ActiveScene.get());
					else
						m_HoveredEntity = Entity();
				}
				else
				{
					m_HoveredEntity = Entity();
				}
			}
			else
			{
				m_HoveredEntity = Entity();
			}

			void* textureID = m_Framebuffer->GetImGuiAttachmentId();
			// Post-processing is per camera: the preview uses the primary camera's CameraComponent::PostProcessing.
			m_ViewportPostSettings = PostProcessingSettings();
			if (m_ActiveScene)
			{
				Entity primaryCam = m_ActiveScene->GetPrimaryCameraEntity();
				if (primaryCam && primaryCam.HasComponent<CameraComponent>())
					m_ViewportPostSettings = primaryCam.GetComponent<CameraComponent>().PostProcessing;
			}
			if (m_ViewportPostSettings.EnablePostProcessing)
			{
				Ref<Framebuffer> processed = PostProcessing::Process(m_Framebuffer, 0,
					(uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y, m_ViewportPostSettings);
				if (processed)
					textureID = processed->GetImGuiAttachmentId(0);
			}

			ImGui::Image(
				textureID,
				ImVec2{ m_ViewportSize.x, m_ViewportSize.y },
				ImVec2{ 0, 1 }, ImVec2{ 1, 0 });

			// Drag-drop onto viewport
			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload =
					ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
				{
					const PathChar* pathStr = (const PathChar*)payload->Data;
					std::filesystem::path path =
						std::filesystem::path(g_AssetPath) / pathStr;
					std::string ext = path.extension().string();
					for (auto& c : ext) c = (char)tolower(c);

					if (ext == ".waffle")
					{
						OpenScene(path);
					}
					else if (ext == ".prefab")
					{
						Entity instantiated = SceneSerializer::DeserializePrefabToEntity(m_ActiveScene.get(), path.string());
						if (instantiated)
						{
							m_ActiveScene->CreateRuntimePhysicsBody(instantiated); // no-op in edit mode
							UndoManager::NotifyCreatedTree(instantiated);
							m_SceneHierarchyPanel.SetSelectedEntity(instantiated);
						}
					}
					else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg")
					{
						Entity target = m_HoveredEntity
							? m_HoveredEntity
							: m_SceneHierarchyPanel.GetSelectedEntity();
						if (target)
						{
							if (target.HasComponent<TilemapComponent>())
							{
								// Texture drop on a tilemap sets its tilesheet, never a full-sheet sprite renderer (fixed size).
								auto& tm = target.GetComponent<TilemapComponent>();
								tm.TilesetTexture = Texture2D::Create(path.string(), tm.FilterMode);
								tm.TexturePath = GetNormalizedAssetPath(path.string());
								tm.TileCache.clear();
							}
							else
							{
								if (!target.HasComponent<SpriteRendererComponent>())
									target.AddComponent<SpriteRendererComponent>();
								auto& src = target.GetComponent<SpriteRendererComponent>();
								src.Texture = Texture2D::Create(path.string(), src.FilterMode);
							}
						}
					}
					else if (ext == ".cs")
					{
						Entity target = m_HoveredEntity
							? m_HoveredEntity
							: m_SceneHierarchyPanel.GetSelectedEntity();
						if (target)
						{
							if (!target.HasComponent<ScriptComponent>())
								target.AddComponent<ScriptComponent>();
							auto& sc = target.GetComponent<ScriptComponent>();
							std::string relStr =
								std::filesystem::relative(path, g_AssetPath).string();
							sc.ScriptPaths.push_back(relStr);
							CSharpScriptEngine::ScrapeFieldsFromScript(path, relStr, sc);
						}
					}
				}
				ImGui::EndDragDropTarget();
			}

			// Transform gizmos
			Entity selectedEntity = m_SceneHierarchyPanel.GetSelectedEntity();
			// Record the state before Manipulate applies its first movement.
			if (!m_UndoGizmoActive && selectedEntity && m_SceneState == SceneState::Edit &&
				m_GizmoType != -1 && m_ViewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				UndoManager::CaptureBefore(selectedEntity);

			// Collider edit mode: the gizmo drives the collider, not the transform (Translate = offset, Scale = size/radius); no rotate.
			if (m_ColliderEditMode && selectedEntity && m_SceneState == SceneState::Edit)
			{
				const bool editBox = m_ColliderEditTarget == ColliderEditTarget::Box && selectedEntity.HasComponent<BoxCollider2DComponent>();
				const bool editCircle = m_ColliderEditTarget == ColliderEditTarget::Circle && selectedEntity.HasComponent<CircleCollider2DComponent>();
				if (!editBox && !editCircle)
				{
					m_ColliderEditMode = false;
				}
				else if (m_GizmoType == ImGuizmo::OPERATION::TRANSLATE || m_GizmoType == ImGuizmo::OPERATION::SCALE)
				{
					const glm::mat4& cameraProjection = m_EditorCamera.GetProjection();
					glm::mat4        cameraView = m_EditorCamera.GetViewMatrix();

					ImGuizmo::SetOrthographic(cameraProjection[3][3] == 1.0f);
					ImGuizmo::SetDrawlist();
					ImGuizmo::SetRect(
						m_ViewportBounds[0].x, m_ViewportBounds[0].y,
						m_ViewportBounds[1].x - m_ViewportBounds[0].x,
						m_ViewportBounds[1].y - m_ViewportBounds[0].y);

					ColliderFrame frame = GetColliderFrame(m_ActiveScene->GetWorldTransform(selectedEntity));

					glm::vec2 offset;
					glm::vec2 sizeVec;
					if (editBox)
					{
						auto& bc2d = selectedEntity.GetComponent<BoxCollider2DComponent>();
						offset = bc2d.Offset;
						sizeVec = bc2d.Size * 2.0f;
					}
					else
					{
						auto& cc2d = selectedEntity.GetComponent<CircleCollider2DComponent>();
						offset = cc2d.Offset;
						sizeVec = glm::vec2(cc2d.Radius * 2.0f);
					}

					glm::mat4 colliderMatrix =
						glm::translate(glm::mat4(1.0f), frame.Position)
						* glm::rotate(glm::mat4(1.0f), frame.Rotation, glm::vec3(0.0f, 0.0f, 1.0f))
						* glm::translate(glm::mat4(1.0f), glm::vec3(offset, 0.0f))
						* glm::scale(glm::mat4(1.0f), glm::vec3(frame.ExtX * sizeVec.x, frame.ExtY * sizeVec.y, 1.0f));

					bool snap = Input::IsKeyPressed(Key::LeftControl);
					float snapValues[3] = { 0.1f, 0.1f, 0.1f };

					ImGuizmo::Manipulate(
						glm::value_ptr(cameraView),
						glm::value_ptr(cameraProjection),
						(ImGuizmo::OPERATION)m_GizmoType,
						ImGuizmo::LOCAL,
						glm::value_ptr(colliderMatrix),
						nullptr,
						snap ? snapValues : nullptr);

					if (ImGuizmo::IsUsing())
					{
						glm::vec3 translation, rotationDeg, scale;
						ImGuizmo::DecomposeMatrixToComponents(
							glm::value_ptr(colliderMatrix),
							glm::value_ptr(translation),
							glm::value_ptr(rotationDeg),
							glm::value_ptr(scale));

						// Undo the body rotation so the offset stays body-local, like the physics setup.
						glm::vec2 delta = glm::vec2(translation.x, translation.y) - glm::vec2(frame.Position);
						glm::vec2 localOffset(
							cosf(-frame.Rotation) * delta.x - sinf(-frame.Rotation) * delta.y,
							sinf(-frame.Rotation) * delta.x + cosf(-frame.Rotation) * delta.y);

						if (editBox)
						{
							auto& bc2d = selectedEntity.GetComponent<BoxCollider2DComponent>();
							if (m_GizmoType == ImGuizmo::OPERATION::TRANSLATE)
								bc2d.Offset = localOffset;
							else
							{
								bc2d.Size = glm::vec2(
									std::max(scale.x / (2.0f * frame.ExtX), 0.01f),
									std::max(scale.y / (2.0f * frame.ExtY), 0.01f));
							}
						}
						else
						{
							auto& cc2d = selectedEntity.GetComponent<CircleCollider2DComponent>();
							if (m_GizmoType == ImGuizmo::OPERATION::TRANSLATE)
								cc2d.Offset = localOffset;
							else
							{
								cc2d.Radius = std::max(std::max(scale.x / frame.ExtX, scale.y / frame.ExtY) * 0.5f, 0.01f);
							}
						}
					}

					// Hint + exit affordance while editing.
					ImGui::SetCursorScreenPos(ImVec2(m_ViewportBounds[0].x + 12.0f, m_ViewportBounds[0].y + 46.0f));
					ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.1f, 1.0f),
						"Editing %s Collider - Translate moves offset, Scale resizes (Esc to stop)",
						editBox ? "Box" : "Circle");
				}
			}
			else if (selectedEntity && m_GizmoType != -1 && selectedEntity.HasComponent<TransformComponent>())
			{
				const glm::mat4& cameraProjection = m_EditorCamera.GetProjection();
				glm::mat4        cameraView = m_EditorCamera.GetViewMatrix();

				ImGuizmo::SetOrthographic(cameraProjection[3][3] == 1.0f);
				ImGuizmo::SetDrawlist();
				ImGuizmo::SetRect(
					m_ViewportBounds[0].x, m_ViewportBounds[0].y,
					m_ViewportBounds[1].x - m_ViewportBounds[0].x,
					m_ViewportBounds[1].y - m_ViewportBounds[0].y);

				auto& tc = selectedEntity.GetComponent<TransformComponent>();
				// Manipulate in world space so parented entities show the gizmo where they render
				glm::mat4 transform = m_ActiveScene->GetWorldTransform(selectedEntity);

				bool  snap = Input::IsKeyPressed(Key::LeftControl);
				float snapValue = (m_GizmoType == ImGuizmo::OPERATION::ROTATE)
					? 45.0f : 0.5f;
				float snapValues[3] = { snapValue, snapValue, snapValue };

				if (m_SceneState == SceneState::Edit)
				{
					ImGuizmo::Manipulate(
						glm::value_ptr(cameraView),
						glm::value_ptr(cameraProjection),
						(ImGuizmo::OPERATION)m_GizmoType,
						ImGuizmo::LOCAL,
						glm::value_ptr(transform),
						nullptr,
						snap ? snapValues : nullptr);

					if (ImGuizmo::IsUsing())
					{
						// Convert the manipulated world matrix back into parent-local space
						glm::mat4 localTransform = transform;
						Entity parentEntity = m_ActiveScene->GetParent(selectedEntity);
						if (parentEntity && parentEntity.HasComponent<TransformComponent>())
							localTransform = glm::inverse(m_ActiveScene->GetWorldTransform(parentEntity)) * transform;

						glm::vec3 translation, rotationDeg, scale;
						ImGuizmo::DecomposeMatrixToComponents(
							glm::value_ptr(localTransform),
							glm::value_ptr(translation),
							glm::value_ptr(rotationDeg),
							glm::value_ptr(scale));

						scale.x = std::max(scale.x, 0.0001f);
						scale.y = std::max(scale.y, 0.0001f);
						scale.z = std::max(scale.z, 0.0001f);

						glm::vec3 rotationRad = glm::radians(rotationDeg);
						glm::vec3 deltaRotation = rotationRad - tc.Rotation;
						for (int i = 0; i < 3; i++)
						{
							while (deltaRotation[i] > glm::pi<float>())
								deltaRotation[i] -= glm::two_pi<float>();
							while (deltaRotation[i] < -glm::pi<float>())
								deltaRotation[i] += glm::two_pi<float>();
						}

						tc.Translation = translation;
						tc.Rotation += deltaRotation;
						tc.Scale = scale;
					}
				}
			}

			// Tile painting
			if (m_SceneState == SceneState::Edit && m_TilePaintMode != 0)
			{
				Entity tileEnt = m_SceneHierarchyPanel.GetSelectedEntity();
				if (tileEnt && tileEnt.HasComponent<TilemapComponent>())
				{
					auto& tm = tileEnt.GetComponent<TilemapComponent>();
					glm::vec2 world(0.0f);
					const ImVec2 mouse = ImGui::GetMousePos();
					// Tile size = entity scale (per axis).
					glm::mat4 tileXf = m_ActiveScene->GetWorldTransform(tileEnt);
					glm::vec2 entPos(tileXf[3].x, tileXf[3].y);
					glm::vec2 tileScale(glm::length(tileXf[0]), glm::length(tileXf[1]));
					bool unprojected = false;
					if (m_ViewportHovered && tileScale.x > 0.0f && tileScale.y > 0.0f)
					{
						unprojected = ScreenToWorldEditor(m_EditorCamera,
							ImVec2(m_ViewportBounds[0].x, m_ViewportBounds[0].y),
							ImVec2(m_ViewportBounds[1].x, m_ViewportBounds[1].y),
							mouse, world, tileXf[3].z);
					}

					if (unprojected && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing())
					{
						// Grid-relative coords: scale IS the tile size.
						glm::vec2 local = (world - entPos) / tileScale;
						int tx = (int)std::floor(local.x);
						int ty = (int)std::floor(local.y);

						if (Input::IsMouseButtonPressed(Mouse::ButtonLeft) ||
							Input::IsMouseButtonHeld(Mouse::ButtonLeft))
						{
							if (m_TilePaintMode == 2)
								tm.Tiles.erase({ tx, ty });
							else if (m_TilePaletteIndex >= 0)
								tm.Tiles[{ tx, ty }] = m_TilePaletteIndex;
						}
					}
				}
			}

			}
		}
		// Undo capture for gizmo edits: snapshot on grab, commit on release.
		{
			Entity gizmoEntity = m_SceneHierarchyPanel.GetSelectedEntity();
			bool gizmoBusy = ImGuizmo::IsUsing() && gizmoEntity && m_GizmoType != -1;
			if (gizmoBusy && !m_UndoGizmoActive)
			{
				m_UndoGizmoActive = true;
			}
			else if (!ImGuizmo::IsUsing() && m_UndoGizmoActive)
			{
				UndoManager::Commit(m_SceneHierarchyPanel.GetSelectedEntity());
				m_UndoGizmoActive = false;
			}
		}

		ImGui::End();
		ImGui::PopStyleVar();

		ImGui::End(); // DockSpace
	}

	// UI sub-panels

	void EditorLayer::ResetWorkspaceLayout(unsigned int dockspaceID, const ImVec2& size)
	{
		ImGui::DockBuilderRemoveNode(dockspaceID);
		ImGui::DockBuilderAddNode(dockspaceID, ImGuiDockNodeFlags_DockSpace);
		ImGui::DockBuilderSetNodeSize(dockspaceID, size);
		ImGuiID center = dockspaceID;
		ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.25f, nullptr, &center);
		ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.23f, nullptr, &center);
		ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.28f, nullptr, &center);
		ImGui::DockBuilderDockWindow("Scene Hierarchy", left);
		ImGui::DockBuilderDockWindow("Properties", right);
		ImGui::DockBuilderDockWindow("Tile Palette", right);
		ImGui::DockBuilderDockWindow("Settings", right);
		ImGui::DockBuilderDockWindow("Stats", right);
		ImGui::DockBuilderDockWindow("AI Debugger", right);
		ImGui::DockBuilderDockWindow("Content Browser", bottom);
		ImGui::DockBuilderDockWindow("Console", bottom);
		ImGui::DockBuilderDockWindow("Animation Editor", bottom);
		ImGui::DockBuilderDockWindow("Spritesheet Editor", center);
		ImGui::DockBuilderDockWindow("Viewport", center);
		ImGui::DockBuilderFinish(dockspaceID);
	}

	void EditorLayer::UI_WorkspaceToolbar()
	{
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 7));
		ImGui::BeginChild("Workspace toolbar", ImVec2(0, ImGui::GetFrameHeight() + 14), ImGuiChildFlags_AlwaysUseWindowPadding,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		const float toolbarWidth = ImGui::GetWindowWidth();
		if (toolbarWidth >= 560)
		{
			const float contextWidth = std::max(100.0f, (toolbarWidth - 240) * 0.5f - 24);
			ImGui::BeginChild("Project context", ImVec2(contextWidth, ImGui::GetFrameHeight()), ImGuiChildFlags_None,
				ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
			ImGui::AlignTextToFramePadding();
			ImGui::TextColored(UI::Theme::Accent, "WAFFLE");
			if (toolbarWidth > 820)
			{
				ImGui::SameLine(0, 16);
				ImGui::TextUnformatted(m_ProjectName.empty() ? "2D Workspace" : m_ProjectName.c_str());
				if (toolbarWidth > 1100)
				{
					ImGui::SameLine();
					ImGui::TextColored(UI::Theme::TextFaint, "/ %s", m_InPrefabEditMode ? m_PrefabEditPath.stem().string().c_str() : m_ActiveScene->GetName().c_str());
				}
			}
			ImGui::EndChild();
			ImGui::SameLine(0, 12);
		}
		UI_Toolbar();
		if (toolbarWidth >= 380)
		{
			ImGui::SameLine();
			ImGui::TextColored(m_SceneState == SceneState::Play ? UI::Theme::Success : UI::Theme::TextDim,
				"%s", m_PendingPlayAfterCompile ? "Compiling..." : m_InPrefabEditMode ? "Prefab" :
				m_SceneState == SceneState::Edit ? "Edit" : m_ActiveScene->IsPaused() ? "Paused" : "Playing");
		}
		if (toolbarWidth > 1120)
		{
			ImGui::SameLine();
			ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX() + 12, ImGui::GetWindowWidth() - 290));
			if (UI::GhostButton("Commands")) m_ShowCommandPalette = true;
			UI::Tooltip("Find an editor action (Ctrl+Shift+P)");
			ImGui::SameLine();
			if (UI::GhostButton("Save")) SaveScene();
			UI::Tooltip("Save scene or prefab (Ctrl+S)");
			ImGui::SameLine();
			if (UI::GhostButton("Export")) { PrepareExport(); m_ShowExportModal = true; }
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
	}

	void EditorLayer::UI_Statusbar()
	{
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 5));
		ImGui::BeginChild("Workspace status", ImVec2(0, 28), ImGuiChildFlags_AlwaysUseWindowPadding,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		ImGui::TextColored(UI::Theme::TextDim, "%s", m_InPrefabEditMode ? m_PrefabEditPath.filename().string().c_str() :
			m_EditorScenePath.empty() ? "Untitled scene" : m_EditorScenePath.filename().string().c_str());
		if (ImGui::GetWindowWidth() > 700)
		{
			ImGui::SameLine();
			ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX() + 20, ImGui::GetWindowWidth() - 430));
			ImGui::TextColored(UI::Theme::TextFaint, "%s   |   %.0f FPS   |   %d x %d   |   Ctrl+Shift+P",
				Renderer::GetAPI() == RendererAPI::API::OpenGL ? "OpenGL" : "Vulkan",
				ImGui::GetIO().Framerate, (int)m_ViewportSize.x, (int)m_ViewportSize.y);
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
	}

	void EditorLayer::FocusSelection()
	{
		Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
		if (!selected || m_SceneState != SceneState::Edit) return;
		const glm::mat4 world = m_ActiveScene->GetWorldTransform(selected);
		m_EditorCamera.SetFocalPoint(glm::vec3(world[3]));
		const float aspect = m_ViewportSize.y > 0 ? std::max(0.1f, m_ViewportSize.x / m_ViewportSize.y) : 1;
		const float extent = std::max(glm::length(glm::vec3(world[0])) / aspect, glm::length(glm::vec3(world[1])));
		m_EditorCamera.SetDistance(std::max(2.0f, extent * 0.75f / std::tan(glm::radians(15.0f))));
	}

	void EditorLayer::ApplyHistory(bool redo)
	{
		if (m_SceneState != SceneState::Edit || !m_ActiveScene) return;
		Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
		const uint64_t selectedID = selected ? (uint64_t)selected.GetUUID() : 0;
		m_SceneHierarchyPanel.SetSelectedEntity({});
		m_HoveredEntity = {};
		if (redo) UndoManager::Redo(m_ActiveScene.get()); else UndoManager::Undo(m_ActiveScene.get());
		if (selectedID) m_SceneHierarchyPanel.SetSelectedEntity(m_ActiveScene->GetEntityByUUID(selectedID));
	}

	void EditorLayer::HandleShortcuts()
	{
		const auto global = ImGuiInputFlags_RouteGlobal;
		if (ImGuizmo::IsUsing() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_P, global)) m_ShowCommandPalette = true;
		if (ImGui::GetIO().WantTextInput) return;
		if (ImGui::Shortcut(ImGuiKey_F5, global) && !m_PendingPlayAfterCompile)
		{
			if (m_SceneState == SceneState::Play) OnSceneStop(); else OnScenePlay();
		}
		// Saving persists the editor scene, including while previewing its runtime copy.
		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, global)) SaveScene();
		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S, global) && !m_InPrefabEditMode) SaveSceneAs();
		if (m_SceneState == SceneState::Play)
		{
			if (ImGui::Shortcut(ImGuiKey_F6, global)) m_ActiveScene->SetPaused(!m_ActiveScene->IsPaused());
			if (ImGui::Shortcut(ImGuiKey_F7, global) && m_ActiveScene->IsPaused()) m_ActiveScene->Step();
			return;
		}
		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, global)) OpenScene();
		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_N, global)) NewScene();
		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D, global)) OnDuplicateEntity();
		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, global)) ApplyHistory(false);
		const bool redoShift = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, global);
		const bool redoY = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, global);
		if (redoShift || redoY) ApplyHistory(true);
		if (!m_ViewportFocused || ImGui::IsAnyItemActive()) return;
		if (ImGui::Shortcut(ImGuiKey_Q, global)) m_GizmoType = -1;
		if (ImGui::Shortcut(ImGuiKey_W, global)) m_GizmoType = ImGuizmo::TRANSLATE;
		if (ImGui::Shortcut(ImGuiKey_E, global)) m_GizmoType = ImGuizmo::ROTATE;
		if (ImGui::Shortcut(ImGuiKey_R, global)) m_GizmoType = ImGuizmo::SCALE;
		if (ImGui::Shortcut(ImGuiKey_F, global)) FocusSelection();
		if (ImGui::Shortcut(ImGuiKey_Escape, global)) ExitColliderEditMode();
	}

	void EditorLayer::UI_CommandPalette()
	{
		if (m_ShowCommandPalette)
		{
			ImGui::OpenPopup("Command Palette");
			m_ShowCommandPalette = false;
			m_FocusCommandSearch = true;
			m_CommandSearch[0] = '\0';
			m_CommandSelection = 0;
		}
		const auto* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(std::max(220.0f, std::min(580.0f, viewport->WorkSize.x - 32)),
			std::max(160.0f, std::min(430.0f, viewport->WorkSize.y - 32))), ImGuiCond_Appearing);
		if (!ImGui::BeginPopup("Command Palette", ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) return;
		ImGui::TextColored(UI::Theme::TextDim, "COMMANDS");
		if (m_FocusCommandSearch) { ImGui::SetKeyboardFocusHere(); m_FocusCommandSearch = false; }
		ImGui::SetNextItemWidth(-1);
		if (ImGui::InputTextWithHint("##command", "Search actions...", m_CommandSearch, sizeof(m_CommandSearch))) m_CommandSelection = 0;
		ImGui::Separator();
		struct Command { const char* Label; const char* Shortcut; bool Enabled; std::function<void()> Run; };
		const bool editing = m_SceneState == SceneState::Edit;
		const bool selected = (bool)m_SceneHierarchyPanel.GetSelectedEntity();
		std::vector<Command> commands = {
			{"Save Scene / Prefab", "Ctrl+S", true, [this] { SaveScene(); }},
			{"Save Scene As...", "Ctrl+Shift+S", !m_InPrefabEditMode, [this] { SaveSceneAs(); }},
			{"New Scene", "Ctrl+N", editing, [this] { NewScene(); }},
			{"Open Scene...", "Ctrl+O", editing, [this] { OpenScene(); }},
			{"New Project...", "", editing, [this] { NewProject(); }},
			{"Open Project...", "", editing, [this] { OpenProject(); }},
			{"Undo", "Ctrl+Z", editing && UndoManager::CanUndo(), [this] { ApplyHistory(false); }},
			{"Redo", "Ctrl+Shift+Z", editing && UndoManager::CanRedo(), [this] { ApplyHistory(true); }},
			{"Duplicate Entity", "Ctrl+D", editing && selected, [this] { OnDuplicateEntity(); }},
			{"Frame Selection", "F", editing && selected, [this] { FocusSelection(); }},
			{editing ? "Play Scene" : "Stop Playback", "F5", !m_PendingPlayAfterCompile && !m_InPrefabEditMode, [this, editing] { if (editing) OnScenePlay(); else OnSceneStop(); }},
			{"Project Settings", "", true, [this] { m_ShowProjectTab = true; }},
			{"Export Project...", "", true, [this] { PrepareExport(); m_ShowExportModal = true; }},
			{"Show Content Browser", "", true, [] { ImGui::SetWindowFocus("Content Browser"); }},
			{"Show Console", "", true, [] { ImGui::SetWindowFocus("Console"); }},
			{"Toggle Animation Editor", "", true, [this] { m_ShowAnimationEditor = !m_ShowAnimationEditor; }},
			{"Toggle Spritesheet Editor", "", true, [this] { m_ShowSpritesheetEditor = !m_ShowSpritesheetEditor; }},
			{"Toggle Tile Palette", "", true, [this] { m_ShowTilePalette = !m_ShowTilePalette; }},
			{"Toggle Statistics", "", true, [this] { m_ShowStats = !m_ShowStats; }},
			{"Toggle Viewport Settings", "", true, [this] { m_ShowSettingsPanel = !m_ShowSettingsPanel; }},
			{"Reset Workspace Layout", "", true, [this] { m_ResetLayout = true; }}
		};
		auto lowercase = [](std::string value) {
			for (auto& c : value) c = (char)std::tolower((unsigned char)c);
			return value;
		};
		const std::string query = lowercase(m_CommandSearch);
		std::vector<size_t> matches;
		for (size_t i = 0; i < commands.size(); ++i)
			if (lowercase(commands[i].Label).find(query) != std::string::npos) matches.push_back(i);
		if (!matches.empty()) m_CommandSelection = std::clamp(m_CommandSelection, 0, (int)matches.size() - 1);
		const bool moveUp = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
		const bool moveDown = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
		if (moveUp && !matches.empty()) m_CommandSelection = std::max(0, m_CommandSelection - 1);
		if (moveDown && !matches.empty()) m_CommandSelection = std::min((int)matches.size() - 1, m_CommandSelection + 1);
		int chosen = -1;
		if (ImGui::IsKeyPressed(ImGuiKey_Enter) && !matches.empty()) chosen = (int)matches[m_CommandSelection];
		ImGui::BeginChild("Command results", ImVec2(0, -28), false);
		for (size_t row = 0; row < matches.size(); ++row)
		{
			auto& command = commands[matches[row]];
			ImGui::PushID((int)matches[row]);
			ImGui::BeginDisabled(!command.Enabled);
			if (ImGui::Selectable(command.Label, (int)row == m_CommandSelection, 0, ImVec2(0, 27))) chosen = (int)matches[row];
			if ((int)row == m_CommandSelection && (moveUp || moveDown)) ImGui::SetScrollHereY();
			if (command.Shortcut[0] && ImGui::GetWindowWidth() > 440)
			{
				ImGui::SameLine(std::max(240.0f, ImGui::GetContentRegionAvail().x - 140));
				ImGui::TextColored(UI::Theme::TextFaint, "%s", command.Shortcut);
			}
			ImGui::EndDisabled();
			ImGui::PopID();
		}
		if (matches.empty()) UI::EmptyState("No matching actions", "Try scene, export, or layout.");
		ImGui::EndChild();
		ImGui::TextColored(UI::Theme::TextFaint, "Up / Down to navigate    Enter to run    Esc to close");
		std::function<void()> action;
		if (chosen >= 0 && commands[chosen].Enabled) { action = commands[chosen].Run; ImGui::CloseCurrentPopup(); }
		if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		// File dialogs and scene switches happen after the popup's ImGui scope is closed.
		if (action) action();
	}

	void EditorLayer::UI_GizmoToolbar()
	{
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 6));
		ImGui::BeginChild("Viewport tools", ImVec2(0, ImGui::GetFrameHeight() + 12), ImGuiChildFlags_AlwaysUseWindowPadding,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		const bool editing = m_SceneState == SceneState::Edit;
		const bool compact = ImGui::GetWindowWidth() < 480;
		ImGui::BeginDisabled(!editing);
		auto tool = [&](const char* label, int operation, const char* hint) {
			if (UI::ToggleChip(label, m_GizmoType == operation)) m_GizmoType = operation;
			UI::Tooltip(hint);
		};
		tool(compact ? "Q" : "Select", -1, "Select entities (Q)"); ImGui::SameLine();
		tool(compact ? "W" : "Move", ImGuizmo::TRANSLATE, "Move selection (W). Hold Ctrl to snap."); ImGui::SameLine();
		tool(compact ? "E" : "Rotate", ImGuizmo::ROTATE, "Rotate selection (E). Hold Ctrl to snap."); ImGui::SameLine();
		tool(compact ? "R" : "Scale", ImGuizmo::SCALE, "Scale selection (R). Hold Ctrl to snap.");
		ImGui::SameLine();
		ImGui::BeginDisabled(!m_SceneHierarchyPanel.GetSelectedEntity());
		if (UI::GhostButton("Frame")) FocusSelection();
		UI::Tooltip("Frame selection (F)");
		ImGui::EndDisabled();
		ImGui::EndDisabled();
		if (ImGui::GetWindowWidth() > 680)
		{
			ImGui::SameLine();
			ImGui::TextColored(UI::Theme::TextFaint, "Middle drag to pan  /  Scroll to zoom");
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
	}

	void EditorLayer::UI_TilePalette()
	{
		ImGui::Begin("Tile Palette");

		Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
		if (!selected || !selected.HasComponent<TilemapComponent>() || m_SceneState != SceneState::Edit)
		{
			m_TilePaintMode = 0;
			ImGui::TextDisabled("Select a Tilemap entity to paint tiles");
			ImGui::End();
			return;
		}

		auto& tm = selected.GetComponent<TilemapComponent>();
		if (!tm.TilesetTexture || tm.TileSize <= 0)
		{
			m_TilePaintMode = 0;
			ImGui::TextDisabled("Assign a tilesheet in the Tilemap inspector");
			ImGui::End();
			return;
		}

		// Mode row
		{
			ImGui::PushStyleColor(ImGuiCol_Text,
				m_TilePaintMode == 1 ? UI::Theme::Accent : UI::Theme::Text);
			if (ImGui::Button("Paint", ImVec2(64.0f, 26.0f)) && m_TilePaletteIndex >= 0)
				m_TilePaintMode = 1;
			ImGui::PopStyleColor();

			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Text,
				m_TilePaintMode == 2 ? UI::Theme::Danger : UI::Theme::Text);
			if (ImGui::Button("Erase", ImVec2(64.0f, 26.0f)))
				m_TilePaintMode = 2;
			ImGui::PopStyleColor();

			ImGui::SameLine();
			if (ImGui::Button("Off", ImVec2(52.0f, 26.0f)))
				m_TilePaintMode = 0;

			ImGui::TextDisabled("%s",
				m_TilePaintMode == 0 ? "Left-drag in the viewport after picking a tile"
				: m_TilePaintMode == 2 ? "Left-drag in the viewport to erase"
				: "Left-drag in the viewport to paint");
		}

		// Sheet with tile grid, solid markers and selection highlight.
		const float texW = (float)tm.TilesetTexture->GetWidth();
		const float texH = (float)tm.TilesetTexture->GetHeight();
		const float scale = ImGui::GetContentRegionAvail().x / texW;
		const ImVec2 disp = { texW * scale, texH * scale };
		const ImVec2 tl = ImGui::GetCursorScreenPos();
		ImDrawList* dl = ImGui::GetWindowDrawList();

		ImGuiLayer::BeginTextureSamplerPassthrough(dl);
		dl->AddImage((ImTextureID)tm.TilesetTexture->GetImGuiTextureId(),
			tl, { tl.x + disp.x, tl.y + disp.y }, ImVec2(0, 1), ImVec2(1, 0));
		ImGuiLayer::EndTextureSamplerPassthrough(dl);

		ImGui::InvisibleButton("##PaletteImage", disp);
		const bool imageHovered = ImGui::IsItemHovered();

		// Solid tile set from the collider component (if present).
		TilemapColliderComponent* tmc = nullptr;
		if (selected.HasComponent<TilemapColliderComponent>())
			tmc = &selected.GetComponent<TilemapColliderComponent>();
		auto isSolidTile = [tmc](int idx)
		{
			return tmc && std::find(tmc->SolidTileIndices.begin(), tmc->SolidTileIndices.end(), idx)
				!= tmc->SolidTileIndices.end();
		};

		const int cols = tm.TileColumns();
		const int rows = tm.TileRows();
		const float cell = (float)tm.TileSize * scale;

		for (int r = 0; r < rows; r++)
		{
			for (int c = 0; c < cols; c++)
			{
				const int idx = r * cols + c;
				const ImVec2 cMin = { tl.x + c * cell, tl.y + r * cell };
				const ImVec2 cMax = { cMin.x + cell, cMin.y + cell };

				if (isSolidTile(idx))
					dl->AddRectFilled(cMin, cMax, IM_COL32(60, 220, 120, 60));

				if (idx == m_TilePaletteIndex)
				{
					dl->AddRectFilled(cMin, cMax, IM_COL32(255, 200, 40, 45));
					dl->AddRect(cMin, cMax, IM_COL32(255, 200, 40, 255), 0.0f, 0, 2.0f);
				}
				else
				{
					dl->AddRect(cMin, cMax, IM_COL32(255, 255, 255, 28));
				}
			}
		}

		if (imageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			const ImVec2 m = ImGui::GetMousePos();
			const int c = (int)((m.x - tl.x) / cell);
			const int r = (int)((m.y - tl.y) / cell);
			if (c >= 0 && c < cols && r >= 0 && r < rows)
			{
				m_TilePaletteIndex = r * cols + c;
				m_TilePaintMode = 1;
			}
		}

		// Solid marking for the selected tile.
		if (m_TilePaletteIndex >= 0)
		{
			ImGui::Spacing();
			ImGui::TextDisabled("Tile %d selected", m_TilePaletteIndex);
			if (tmc)
			{
				bool solid = isSolidTile(m_TilePaletteIndex);
				if (ImGui::Checkbox("Solid (collides)", &solid))
				{
					auto& v = tmc->SolidTileIndices;
					auto it = std::find(v.begin(), v.end(), m_TilePaletteIndex);
					if (solid && it == v.end())
						v.push_back(m_TilePaletteIndex);
					else if (!solid && it != v.end())
						v.erase(it);
				}
			}
			else
			{
				ImGui::TextDisabled("Add a Tilemap Collider component to");
				ImGui::TextDisabled("mark tiles as solid");
			}
		}

		ImGui::End();
	}

	void EditorLayer::UI_Toolbar()
	{
		const bool playing = m_SceneState == SceneState::Play;
		const bool paused = playing && m_ActiveScene && m_ActiveScene->IsPaused();
		ImGui::BeginDisabled(!m_ActiveScene || m_PendingPlayAfterCompile || m_InPrefabEditMode);
		if (UI::AccentButton(playing ? "Stop" : "Play", ImVec2(74, 0)))
		{
			if (playing) OnSceneStop(); else OnScenePlay();
		}
		UI::Tooltip(playing ? "Stop playback (F5)" : "Play scene (F5)");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!playing);
		if (UI::ToggleChip(paused ? "Resume" : "Pause", paused, ImVec2(78, 0)))
			m_ActiveScene->SetPaused(!paused);
		UI::Tooltip("Pause or resume playback (F6)");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!paused);
		if (UI::GhostButton("Step", ImVec2(64, 0))) m_ActiveScene->Step();
		UI::Tooltip("Advance one frame while paused (F7)");
		ImGui::EndDisabled();
	}

	void EditorLayer::UI_ProjectSettings()
	{
		if (!m_ShowProjectTab)
			return;

		ImGui::SetNextWindowSize(ImVec2(540, 600), ImGuiCond_FirstUseEver);
		ImGui::Begin("Project Settings", &m_ShowProjectTab);

		// Identity
		ImGui::SeparatorText("Identity");

		std::string appNameStr = m_ExportAppNameBuffer;
		UI::BeginPropertyGrid();
		if (UI::PropertyString("Application Name", appNameStr))
		{
			std::snprintf(m_ExportAppNameBuffer, sizeof(m_ExportAppNameBuffer), "%s", appNameStr.c_str());
			SaveProjectSettings();
		}
		UI::EndPropertyGrid();

		// Icon preview
		ImGui::Spacing();
		ImGui::Text("Application Icon");

		// Lazy-load preview texture when path changes
		{
			std::string currentIconPath = m_ExportIconPathBuffer;
			if (currentIconPath != m_ProjectIconPreviewPath)
			{
				m_ProjectIconPreviewPath = currentIconPath;
				m_ProjectIconPreviewTexture =
					(!currentIconPath.empty() && std::filesystem::exists(currentIconPath))
					? Texture2D::Create(currentIconPath)
					: nullptr;
			}
		}

		// Preview button (drag-drop target)
		if (m_ProjectIconPreviewTexture)
		{
			ImGui::ImageButton("##ProjectIcon",
				(ImTextureID)m_ProjectIconPreviewTexture->GetImGuiTextureId(),
				ImVec2(48, 48), ImVec2(0, 1), ImVec2(1, 0));
		}
		else
		{
			ImGui::Button("No Icon##ProjectIconBtn", ImVec2(48, 48));
		}

		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload =
				ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
			{
				std::filesystem::path dropped =
					std::filesystem::path(g_AssetPath) /
					(const PathChar*)payload->Data;
				std::string ext = dropped.extension().string();
				for (auto& c : ext) c = (char)tolower(c);
				if (ext == ".png" || ext == ".jpg" || ext == ".ico")
				{
					std::snprintf(m_ExportIconPathBuffer,
						sizeof(m_ExportIconPathBuffer), "%s",
						dropped.string().c_str());
					SaveProjectSettings();
				}
			}
			ImGui::EndDragDropTarget();
		}

		ImGui::SameLine();
		ImGui::BeginGroup();
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 100.0f);
		ImGui::InputText("##IconPath", m_ExportIconPathBuffer, sizeof(m_ExportIconPathBuffer));
		if (ImGui::IsItemDeactivatedAfterEdit()) SaveProjectSettings();
		ImGui::SameLine();
		if (ImGui::Button("Browse...##IconBrowse"))
		{
			std::string sel = FileDialogs::OpenFile(
				"Image Files (*.png;*.jpg;*.ico)\0*.png;*.jpg;*.ico\0");
			if (!sel.empty())
			{
				std::snprintf(m_ExportIconPathBuffer,
					sizeof(m_ExportIconPathBuffer), "%s", sel.c_str());
				SaveProjectSettings();
			}
		}
		if (ImGui::Button("Clear##IconClear"))
		{
			m_ExportIconPathBuffer[0] = '\0';
			m_ProjectIconPreviewTexture = nullptr;
			m_ProjectIconPreviewPath.clear();
			SaveProjectSettings();
		}
		ImGui::EndGroup();

		// Physics
		ImGui::SeparatorText("Physics");
		UI::BeginPropertyGrid();
		if (UI::PropertyFloat("Gravity Y", m_ProjectGravity, 0.1f, -100.0f, 0.0f))
		{
			if (m_ActiveScene && m_ActiveScene->GetPhysicsWorld())
				m_ActiveScene->GetPhysicsWorld()->SetGravity({ 0.0f, m_ProjectGravity });
			SaveProjectSettings();
		}
		UI::EndPropertyGrid();

		// Post-processing moved out of project settings - edited per camera in the CameraComponent inspector.

		// Scene Order
		ImGui::SeparatorText("Scene Order");
		ImGui::TextDisabled("Index 0 is the start scene. Drag rows or use arrows to reorder.");

		if (ImGui::Button("Refresh##SceneList"))
			RebuildSceneList();

		ImGui::Spacing();

		if (ImGui::BeginTable("SceneOrderTable", 5,
			ImGuiTableFlags_Borders |
			ImGuiTableFlags_RowBg |
			ImGuiTableFlags_ScrollY,
			ImVec2(0.0f, 200.0f)))
		{
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 28.0f);
			ImGui::TableSetupColumn("Scene", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("##up", ImGuiTableColumnFlags_WidthFixed, 24.0f);
			ImGui::TableSetupColumn("##dn", ImGuiTableColumnFlags_WidthFixed, 24.0f);
			ImGui::TableHeadersRow();

			// Cache the current-scene comparison - filesystem::equivalent is a syscall and this runs per row per frame.
			std::filesystem::path normalizedEditorPath =
				m_EditorScenePath.lexically_normal();
			for (int i = 0; i < (int)m_SceneList.size(); i++)
			{
				ImGui::TableNextRow();

				// Highlight currently open scene
				bool isCurrent = !m_EditorScenePath.empty() &&
					m_SceneList[i].lexically_normal() == normalizedEditorPath;
				if (isCurrent)
					ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
						ImGui::ColorConvertFloat4ToU32(ImVec4(0.2f, 0.5f, 0.2f, 0.4f)));

				ImGui::TableSetColumnIndex(0);
				ImGui::Text("%d", i);

				ImGui::TableSetColumnIndex(1);
				std::string stem = m_SceneList[i].stem().string();
				ImGui::PushID(i);
				ImGui::TextUnformatted(stem.c_str());

				if (ImGui::IsItemHovered() &&
					ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
					OpenScene(m_SceneList[i]);

				// Drag source
				if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
				{
					ImGui::SetDragDropPayload("SCENE_ORDER_ITEM", &i, sizeof(int));
					ImGui::Text("Moving: %s", stem.c_str());
					ImGui::EndDragDropSource();
				}
				// Drag target
				if (ImGui::BeginDragDropTarget())
				{
					if (const ImGuiPayload* payload =
						ImGui::AcceptDragDropPayload("SCENE_ORDER_ITEM"))
					{
						int from = *(const int*)payload->Data;
						if (from != i)
						{
							auto tmp = m_SceneList[from];
							m_SceneList.erase(m_SceneList.begin() + from);
							// Erasing shifts rows below 'from' up one - compensate so the drop inserts at the target row either way.
							int to = (from < i) ? i - 1 : i;
							m_SceneList.insert(m_SceneList.begin() + to, tmp);
							SaveProjectSettings();
						}
					}
					ImGui::EndDragDropTarget();
				}
				ImGui::PopID();

				ImGui::TableSetColumnIndex(2);
				{
					std::string fullStr = m_SceneList[i].string();
					ImGui::TextDisabled("%s", fullStr.c_str());
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", fullStr.c_str());
				}

				ImGui::TableSetColumnIndex(3);
				ImGui::PushID(i * 100 + 0);
				if (ImGui::ArrowButton("##up", ImGuiDir_Up) && i > 0)
				{
					std::swap(m_SceneList[i], m_SceneList[i - 1]);
					SaveProjectSettings();
				}
				ImGui::PopID();

				ImGui::TableSetColumnIndex(4);
				ImGui::PushID(i * 100 + 1);
				if (ImGui::ArrowButton("##dn", ImGuiDir_Down) &&
					i < (int)m_SceneList.size() - 1)
				{
					std::swap(m_SceneList[i], m_SceneList[i + 1]);
					SaveProjectSettings();
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
		}

		if (m_SceneList.empty())
			ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.2f, 1.0f),
				"No .waffle scenes found. Save a scene first.");

		// Export shortcut
		ImGui::Spacing();
		ImGui::Separator();
		if (ImGui::Button("Export Project...", ImVec2(-1.0f, 0.0f)))
		{
			PrepareExport();
			SaveProjectSettings();

			std::string projName = m_ProjectName.empty() ? "MyGame" : m_ProjectName;
			std::string appNameStr = m_ExportAppNameBuffer[0] != '\0'
				? m_ExportAppNameBuffer : projName;

			ProjectExporter::ExportOptions options;
			options.ProjectName = projName;
			options.ProjectPath = m_ProjectPath.empty()
				? std::filesystem::current_path()
				: m_ProjectPath;
			options.AppName = appNameStr;
			options.CustomIconPath = m_ExportIconPathBuffer;
			options.Gravity = m_ProjectGravity;

			if (!m_SceneList.empty())
				options.SelectedScenePath = m_SceneList[0].string();

			for (const auto& p : m_SceneList)
				options.SceneList.push_back(p.string());

			std::string errorMsg;
			if (ProjectExporter::ExportProject(options, errorMsg))
				WF_CORE_INFO("Exported to {0}/Exports/{1}.exe", m_ProjectPath.empty() ? std::string("<project>") : m_ProjectPath.string(), appNameStr);
			else
				WF_CORE_ERROR("Export failed: {0}", errorMsg);
		}

		ImGui::End();
	}

	void EditorLayer::UI_SettingsPanel()
	{
		if (!m_ShowSettingsPanel)
			return;

		ImGui::Begin("Settings", &m_ShowSettingsPanel);

		ImGui::SeparatorText("Viewport and Overlay");
		UI::BeginPropertyGrid();
		UI::PropertyCheckbox("Show Selection Outline", m_ShowSelectionOutline);
		UI::PropertyCheckbox("Use Component Colors", m_UseComponentSelectionColor);
		UI::DrawColorEdit4("Outline Color", m_SelectionOutlineColor);
		UI::PropertyFloat("Fill Opacity", m_SelectionFillAlpha, 0.01f, 0.0f, 0.5f);
		UI::PropertyFloat("Corner Rounding", m_SelectionCornerRadius, 0.005f, 0.0f, 0.2f);
		UI::PropertyFloat("Selection Padding", m_SelectionPadding, 0.005f, 0.0f, 0.1f);
		UI::EndPropertyGrid();

		ImGui::End();
	}

	void EditorLayer::UI_ExportModal()
	{
		if (m_ShowExportModal)
		{
			ImGui::OpenPopup("Export Project");
			m_ShowExportModal = false;
		}

		if (!ImGui::BeginPopupModal("Export Project", NULL,
			ImGuiWindowFlags_AlwaysAutoResize))
			return;

		std::string projName = m_ProjectName.empty() ? "MyGame" : m_ProjectName;
		std::string appNameStr = m_ExportAppNameBuffer[0] != '\0'
			? m_ExportAppNameBuffer : projName;

		ImGui::Text("Project: %s", projName.c_str());
		ImGui::Text("Target OS: Windows (x64)");
		ImGui::Separator();

		ImGui::InputText("Application Name",
			m_ExportAppNameBuffer, sizeof(m_ExportAppNameBuffer));

		// Start scene: choosing one rotates it to index 0 in m_SceneList, so Scenes[0] and StartScene in project.wproj agree.
		if (!m_SceneList.empty())
		{
			std::vector<std::string> names;
			std::vector<const char*> items;
			for (const auto& p : m_SceneList)
				names.push_back(p.stem().string());
			for (const auto& n : names)
				items.push_back(n.c_str());

			// Show the current index-0 scene as the selected start scene
			int startIndex = 0;
			if (ImGui::Combo("Start Scene", &startIndex,
				items.data(), (int)items.size()))
			{
				if (startIndex != 0)
				{
					// Rotate chosen scene to the front
					std::rotate(m_SceneList.begin(),
						m_SceneList.begin() + startIndex,
						m_SceneList.begin() + startIndex + 1);
					SaveProjectSettings();
				}
			}
			ImGui::TextDisabled("Index 0 in the Scene Order is always the start scene.");
		}
		else
		{
			ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.2f, 1.0f),
				"No .waffle scenes found in project!");
		}

		// Icon
		ImGui::InputText("App Icon",
			m_ExportIconPathBuffer, sizeof(m_ExportIconPathBuffer));
		ImGui::SameLine();
		if (ImGui::Button("Browse...##ExportIcon"))
		{
			std::string sel = FileDialogs::OpenFile(
				"Image Files (*.png;*.jpg;*.ico)\0*.png;*.jpg;*.ico\0");
			if (!sel.empty())
				std::snprintf(m_ExportIconPathBuffer,
					sizeof(m_ExportIconPathBuffer), "%s", sel.c_str());
		}

		ImGui::Separator();
		ImGui::Text("Output: Projects/%s/Exports/%s.exe",
			projName.c_str(), appNameStr.c_str());
		ImGui::Separator();

		if (!m_ExportStatusMessage.empty())
		{
			if (m_ExportSuccess)
				ImGui::TextColored(ImVec4(0.2f, 0.8f, 0.2f, 1.0f),
					"%s", m_ExportStatusMessage.c_str());
			else
				ImGui::TextColored(ImVec4(0.9f, 0.2f, 0.2f, 1.0f),
					"%s", m_ExportStatusMessage.c_str());
			ImGui::Separator();
		}

		if (ImGui::Button("Export Executable", ImVec2(160, 0)))
		{
			SaveProjectSettings();

			ProjectExporter::ExportOptions options;
			options.ProjectName = projName;
			options.ProjectPath = m_ProjectPath.empty()
				? std::filesystem::current_path()
				: m_ProjectPath;
			options.AppName = appNameStr;
			options.CustomIconPath = m_ExportIconPathBuffer;
			options.Gravity = m_ProjectGravity;

			// Index 0 is always the start scene - no separate SelectedScenePath ambiguity
			if (!m_SceneList.empty())
				options.SelectedScenePath = m_SceneList[0].string();

			for (const auto& p : m_SceneList)
				options.SceneList.push_back(p.string());

			std::string errorMsg;
			if (ProjectExporter::ExportProject(options, errorMsg))
			{
				m_ExportSuccess = true;
				m_ExportStatusMessage = "Exported to Projects/" + projName
					+ "/Exports/" + appNameStr + ".exe";
			}
			else
			{
				m_ExportSuccess = false;
				m_ExportStatusMessage = "Export failed: " + errorMsg;
			}
		}

		ImGui::SameLine();
		if (ImGui::Button("Close", ImVec2(100, 0)))
			ImGui::CloseCurrentPopup();

		ImGui::EndPopup();
	}

	// Events
	void EditorLayer::OnEvent(Waffle::Event& e)
	{
		if (m_SceneState == SceneState::Edit && m_ViewportHovered)
			m_EditorCamera.OnEvent(e);

		EventDispatcher dispatcher(e);
		dispatcher.Dispatch<MouseButtonPressedEvent>(
			WF_BIND_EVENT_FN(EditorLayer::OnMouseButtonPressed));
		dispatcher.Dispatch<WindowDropEvent>(
			WF_BIND_EVENT_FN(EditorLayer::OnWindowDrop));
	}

	bool EditorLayer::OnWindowDrop(WindowDropEvent& e)
	{
		const auto& targetDir = m_ContentBrowserPanel.GetCurrentDirectory();
		if (!std::filesystem::exists(targetDir))
			return false;

		for (const auto& path : e.GetPaths())
		{
			if (std::filesystem::exists(path))
			{
				std::error_code ec;
				std::filesystem::copy(path, targetDir / path.filename(),
					std::filesystem::copy_options::overwrite_existing |
					std::filesystem::copy_options::recursive, ec);
			}
		}
		return true;
	}

	bool EditorLayer::OnMouseButtonPressed(MouseButtonPressedEvent& e)
	{
		// Tile painting owns the click - don't reselect (steal) the tilemap mid-brush.
		if (m_TilePaintMode != 0 && m_ViewportHovered && !ImGuizmo::IsOver())
		{
			Entity tileEnt = m_SceneHierarchyPanel.GetSelectedEntity();
			if (tileEnt && tileEnt.HasComponent<TilemapComponent>())
				return false;
		}

		if (e.GetMouseButton() == Mouse::ButtonLeft &&
			m_ViewportHovered &&
			!ImGuizmo::IsOver() &&
			!Input::IsKeyPressed(Key::LeftControl))
		{
			if (m_HoveredEntity)
				m_SceneHierarchyPanel.SetSelectedEntity(m_HoveredEntity);
		}
		return false;
	}

	// Overlay
	void EditorLayer::OnOverlayRender()
	{
		if (m_SceneState == SceneState::Play)
		{
			Entity camera = m_ActiveScene->GetPrimaryCameraEntity();
			if (!camera) return;
			Renderer2D::BeginScene(
				camera.GetComponent<CameraComponent>().Camera,
				m_ActiveScene->GetWorldTransform(camera));
		}
		else
		{
			Renderer2D::BeginScene(m_EditorCamera);
		}

		// Tile brush preview: the cell under the mouse, tinted by mode.
		if (m_SceneState == SceneState::Edit && m_TilePaintMode != 0 && m_ViewportHovered)
		{
			Entity tileEnt = m_SceneHierarchyPanel.GetSelectedEntity();
			if (tileEnt && tileEnt.HasComponent<TilemapComponent>())
			{
				auto& tm = tileEnt.GetComponent<TilemapComponent>();
				glm::vec2 world;
				const ImVec2 mouse = ImGui::GetMousePos();
				glm::mat4 tileXf = m_ActiveScene->GetWorldTransform(tileEnt);
				glm::vec2 entPos(tileXf[3].x, tileXf[3].y);
				glm::vec2 T(glm::length(tileXf[0]), glm::length(tileXf[1]));
				if (T.x > 0.0f && T.y > 0.0f &&
					ScreenToWorldEditor(m_EditorCamera,
						ImVec2(m_ViewportBounds[0].x, m_ViewportBounds[0].y),
						ImVec2(m_ViewportBounds[1].x, m_ViewportBounds[1].y),
						mouse, world, tileXf[3].z))
				{
					glm::vec2 local = (world - entPos) / T;
					int tx = (int)std::floor(local.x);
					int ty = (int)std::floor(local.y);

					Renderer2D::DrawRect(
						glm::vec3(entPos.x + (tx + 0.5f) * T.x, entPos.y + (ty + 0.5f) * T.y, tileXf[3].z),
						glm::vec2(T.x, T.y),
						m_TilePaintMode == 2 ? glm::vec4(1.0f, 0.4f, 0.4f, 0.9f)
						: glm::vec4(1.0f, 0.8f, 0.2f, 0.9f));
				}
			}
		}

		// Collider outline of the selected entity - green normally, amber while its collider is being edited.
		if (Entity sel = m_SceneHierarchyPanel.GetSelectedEntity())
		{
			ColliderFrame frame = GetColliderFrame(m_ActiveScene->GetWorldTransform(sel));
			glm::vec4 colliderColor = m_ColliderEditMode
				? glm::vec4(1.0f, 0.85f, 0.1f, 1.0f)
				: glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);

			if (sel.HasComponent<BoxCollider2DComponent>())
			{
				auto& bc2d = sel.GetComponent<BoxCollider2DComponent>();
				glm::mat4 transform =
					glm::translate(glm::mat4(1.0f), frame.Position + glm::vec3(0.0f, 0.0f, 0.001f))
					* glm::rotate(glm::mat4(1.0f), frame.Rotation, glm::vec3(0.0f, 0.0f, 1.0f))
					* glm::translate(glm::mat4(1.0f), glm::vec3(bc2d.Offset, 0.0f))
					* glm::scale(glm::mat4(1.0f), glm::vec3(frame.ExtX * bc2d.Size.x * 2.0f, frame.ExtY * bc2d.Size.y * 2.0f, 1.0f));
				Renderer2D::DrawRect(transform, colliderColor);
			}

			if (sel.HasComponent<CircleCollider2DComponent>())
			{
				auto& cc2d = sel.GetComponent<CircleCollider2DComponent>();
				glm::mat4 transform =
					glm::translate(glm::mat4(1.0f), frame.Position + glm::vec3(0.0f, 0.0f, 0.001f))
					* glm::rotate(glm::mat4(1.0f), frame.Rotation, glm::vec3(0.0f, 0.0f, 1.0f))
					* glm::translate(glm::mat4(1.0f), glm::vec3(cc2d.Offset, 0.0f))
					* glm::scale(glm::mat4(1.0f), glm::vec3(frame.ExtX * cc2d.Radius * 2.0f, frame.ExtY * cc2d.Radius * 2.0f, 1.0f));
				Renderer2D::DrawCircle(transform, colliderColor, 0.01f);
			}
		}

		// Debug gizmos (Gizmo.DrawRay/DrawLine/DrawWireCircle): queued by scripts, drawn here, editor only.
		{
			const auto& lines = CSharpScriptEngine::GetPendingDebugLines();
			for (const auto& l : lines)
				Renderer2D::DrawLine(glm::vec3(l.A, 0.002f), glm::vec3(l.B, 0.002f), l.Color);

			const auto& circles = CSharpScriptEngine::GetPendingDebugCircles();
			for (const auto& c : circles)
			{
				glm::mat4 transform = glm::translate(glm::mat4(1.0f), glm::vec3(c.Center, 0.002f))
					* glm::scale(glm::mat4(1.0f), glm::vec3(c.Radius * 2.0f, c.Radius * 2.0f, 1.0f));
				Renderer2D::DrawCircle(transform, c.Color, 0.02f);
			}
		}

		// Selected entity outline
		if (m_ShowSelectionOutline)
		{
			if (Entity sel = m_SceneHierarchyPanel.GetSelectedEntity())
			{
				// No selection box on Cameras or Tilemaps - a tilemap is an infinite grid, picked via its tiles or the hierarchy.
				if (sel && !sel.HasComponent<CameraComponent>() && !sel.HasComponent<TilemapComponent>())
				{
					glm::vec4 outlineColor = m_SelectionOutlineColor;

					if (m_UseComponentSelectionColor)
					{
						if (sel.HasComponent<SpriteRendererComponent>())
						{
							outlineColor = glm::vec4(0.95f, 0.55f, 0.15f, 1.0f); // Warm Orange for Sprites
						}
						else if (sel.HasComponent<CircleRendererComponent>())
						{
							outlineColor = glm::vec4(0.2f, 0.8f, 0.95f, 1.0f); // Cyan for Circles
						}
						else if (sel.HasComponent<Rigidbody2DComponent>() || sel.HasComponent<BoxCollider2DComponent>() || sel.HasComponent<CircleCollider2DComponent>())
						{
							outlineColor = glm::vec4(0.2f, 0.85f, 0.35f, 1.0f); // Green for Physics
						}
						else if (sel.HasComponent<ScriptComponent>())
						{
							outlineColor = glm::vec4(0.35f, 0.65f, 0.98f, 1.0f); // Blue for Script Entities
						}
					}

					glm::mat4 transform = m_ActiveScene->GetWorldTransform(sel);
					if (m_SelectionPadding > 0.0f)
					{
						transform = glm::scale(transform, glm::vec3(1.0f + m_SelectionPadding, 1.0f + m_SelectionPadding, 1.0f));
					}

					// 1. Soft semi-transparent fill overlay with matching rounded corners
					if (m_SelectionFillAlpha > 0.0f)
					{
						glm::vec4 fillColor = outlineColor;
						fillColor.a = m_SelectionFillAlpha;
						Renderer2D::DrawRoundedQuad(transform, fillColor, m_SelectionCornerRadius, 4);
					}

					// 2. Smooth rounded selection outline (no overlapping sharp corner line artifacts)
					Renderer2D::DrawRoundedRect(transform, outlineColor, m_SelectionCornerRadius, 4);
				}
			}
		}

		Renderer2D::EndScene();
	}

	// Project management

	void EditorLayer::NewProject()
	{
		std::snprintf(m_ProjectNameBuffer, sizeof(m_ProjectNameBuffer), "NewProject");
		m_ShowNewProjectModal = true;
	}

	void EditorLayer::OpenProject()
	{
		std::string folderpath = FileDialogs::OpenFolder();
		if (!folderpath.empty())
			OpenProjectAtPath(folderpath);
	}

	void EditorLayer::CreateProject(const std::string& projectName)
	{
		std::filesystem::path baseProjectsDir = "Projects";
		if (!m_ProjectPath.empty())
			baseProjectsDir = m_ProjectPath.parent_path();
		std::filesystem::path projectPath = baseProjectsDir / projectName;
		std::filesystem::path defaultProjPath = FindDefaultProjectPath();
		std::error_code ec;

		if (!defaultProjPath.empty() && std::filesystem::exists(defaultProjPath))
		{
			std::filesystem::create_directories(projectPath, ec);
			std::filesystem::copy(defaultProjPath, projectPath,
				std::filesystem::copy_options::overwrite_existing |
				std::filesystem::copy_options::recursive, ec);

			// Clear old exports
			if (std::filesystem::exists(projectPath / "Exports"))
				std::filesystem::remove_all(projectPath / "Exports", ec);
			std::filesystem::create_directories(projectPath / "Exports", ec);
		}
		else
		{
			std::filesystem::path assetsPath = projectPath / "Assets";
			std::filesystem::create_directories(assetsPath / "Scenes", ec);
			std::filesystem::create_directories(assetsPath / "Textures", ec);
			std::filesystem::create_directories(assetsPath / "Scripts", ec);
			std::filesystem::create_directories(assetsPath / "Prefabs", ec);
			std::filesystem::create_directories(projectPath / "Exports", ec);
		}

		OpenProjectAtPath(projectPath);
		SaveEditorConfig();
	}

	void EditorLayer::OpenProjectAtPath(const std::filesystem::path& projectPath)
	{
		if (!std::filesystem::exists(projectPath))
			return;

		std::filesystem::path assetsPath = projectPath / "Assets";
		if (!std::filesystem::exists(assetsPath))
			assetsPath = projectPath / "assets";
		if (!std::filesystem::exists(assetsPath))
			assetsPath = projectPath;

		m_ProjectName = projectPath.filename().string();
		m_ProjectPath = std::filesystem::absolute(projectPath);
		m_ContentBrowserPanel.SetAssetDirectory(assetsPath);
		CSharpScriptEngine::SetAssetPath(assetsPath);
		SetActiveAssetDirectory(assetsPath);

		std::error_code ec;
		std::filesystem::current_path(projectPath, ec);

		// Ensure project has imgui.ini (copied from master template if missing)
		std::filesystem::path iniPath = projectPath / "imgui.ini";
		if (!std::filesystem::exists(iniPath))
		{
			std::vector<std::filesystem::path> masterCandidates = {
				"Resources/Templates/Blank2D/imgui.ini",
				"Resources/imgui.ini",
				"../WaffleEditor/imgui.ini",
				"WaffleEditor/imgui.ini"
			};
			for (const auto& cand : masterCandidates)
			{
				if (std::filesystem::exists(cand))
				{
					std::filesystem::copy_file(cand, iniPath, std::filesystem::copy_options::overwrite_existing, ec);
					break;
				}
			}
		}

		if (std::filesystem::exists(iniPath))
		{
			ImGui::LoadIniSettingsFromDisk(iniPath.string().c_str());
		}

		// Load saved project settings (gravity, name, icon, scene order)
		std::filesystem::path wfpPath = assetsPath / "project.wproj";
		if (std::filesystem::exists(wfpPath))
		{
			try
			{
				YAML::Node data = YAML::LoadFile(wfpPath.string());
				auto       project = data["Project"];
				if (project)
				{
					if (project["Gravity"])
						m_ProjectGravity = project["Gravity"].as<float>();

					if (project["Name"])
						std::snprintf(m_ExportAppNameBuffer, sizeof(m_ExportAppNameBuffer), "%s",
							project["Name"].as<std::string>().c_str());

					if (project["IconPath"])
						std::snprintf(m_ExportIconPathBuffer, sizeof(m_ExportIconPathBuffer), "%s",
							project["IconPath"].as<std::string>().c_str());

					// Restore saved scene order first, then merge with disk
					if (project["Scenes"])
					{
						m_SceneList.clear();
						for (auto node : project["Scenes"])
						{
						// Stored project-root-relative; older files may hold absolute paths, which still resolve directly.
							std::filesystem::path p = ResolveFromProjectRoot(
								node.as<std::string>(), m_ProjectPath);
							if (std::filesystem::exists(p))
								m_SceneList.push_back(std::filesystem::absolute(p));
						}
					}

					// Post-processing lives on the scene's cameras (CameraComponent) - nothing to load here.
				}
			}
			catch (...) {}
		}

		// Merge: pick up any new scenes not yet in the saved list
		RebuildSceneList();
		UpdateWindowTitle();
		SaveEditorConfig();

		// Open the first available scene
		std::filesystem::path defaultScene;

		// Prefer Scenes/ subdirectory
		if (std::filesystem::exists(assetsPath / "Scenes"))
		{
			for (const auto& entry :
				std::filesystem::directory_iterator(assetsPath / "Scenes"))
			{
				if (entry.is_regular_file() &&
					entry.path().extension() == ".waffle")
				{
					defaultScene = entry.path();
					break;
				}
			}
		}

		// Fall back to any .waffle in assets
		if (defaultScene.empty() && std::filesystem::exists(assetsPath))
		{
			for (const auto& entry :
				std::filesystem::recursive_directory_iterator(assetsPath))
			{
				if (entry.is_regular_file() &&
					entry.path().extension() == ".waffle")
				{
					defaultScene = entry.path();
					break;
				}
			}
		}

		if (!defaultScene.empty())
			OpenScene(defaultScene);
		else
			NewScene();
	}

	std::filesystem::path EditorLayer::FindDefaultProjectPath()
	{
		std::vector<std::filesystem::path> candidates = {
			"Projects/DefaultProject",
			"WaffleEditor/Projects/DefaultProject",
			"../WaffleEditor/Projects/DefaultProject"
		};
		for (const auto& path : candidates)
		{
			if (std::filesystem::exists(path) && std::filesystem::is_directory(path))
				return path;
		}
		return "";
	}

	void EditorLayer::PrepareExport()
	{
		m_ExportStatusMessage = "";
		m_ExportSuccess = false;

		if (m_ExportAppNameBuffer[0] == '\0')
		{
			std::string def = m_ProjectName.empty() ? "MyGame" : m_ProjectName;
			std::snprintf(m_ExportAppNameBuffer, sizeof(m_ExportAppNameBuffer), "%s", def.c_str());
		}

		RebuildSceneList();
	}

	// Scene management
	void EditorLayer::NewScene()
	{
		// Stop playback first: a fresh scene replaces the runtime one, and OnUpdateRuntime without OnRuntimeStart = null physics world.
		if (m_InPrefabEditMode)
			ClosePrefabEditor(true);

		if (m_SceneState != SceneState::Edit)
			OnSceneStop();

		UndoManager::Reset();
		m_EditorScene = CreateRef<Scene>();
		m_EditorScene->SetName("Untitled");
		m_EditorScene->OnViewportResize(
			(uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y);
		m_ActiveScene = m_EditorScene;
		m_SceneHierarchyPanel.SetContext(m_ActiveScene);
		m_ContentBrowserPanel.SetContext(m_ActiveScene);
		m_AnimationEditorPanel.SetContext(m_ActiveScene);
		m_HoveredEntity = Entity();
		m_EditorScenePath.clear();
		UpdateWindowTitle();
	}

	void EditorLayer::OpenScene()
	{
		std::string filepath =
			FileDialogs::OpenFile("Waffle Scene (*.waffle)\0*.waffle\0");
		if (!filepath.empty())
			OpenScene(filepath);
	}

	void EditorLayer::OpenScene(const std::filesystem::path& path)
	{
		if (m_InPrefabEditMode)
			ClosePrefabEditor(true);

		if (m_SceneState != SceneState::Edit)
			OnSceneStop();

		if (path.extension().string() != ".waffle")
		{
			WF_WARN("Could not load {0} - not a scene file", path.filename().string());
			return;
		}

		Ref<Scene>       newScene = CreateRef<Scene>();
		SceneSerializer  serializer(newScene);
		if (serializer.Deserialize(path.string()))
		{
			UndoManager::Reset();
			m_EditorScene = newScene;
			m_EditorScene->SetName(path.stem().string());
			m_EditorScene->OnViewportResize(
				(uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y);
			m_SceneHierarchyPanel.SetContext(m_EditorScene);
			m_ContentBrowserPanel.SetContext(m_EditorScene);
			m_HoveredEntity = Entity();
			m_ActiveScene = m_EditorScene;
			m_EditorScenePath = path;
			UpdateWindowTitle();
			SaveEditorConfig();
		}
	}

	void EditorLayer::SaveScene()
	{
		// Ctrl+S while editing a prefab saves the prefab file.
		if (m_InPrefabEditMode)
		{
			Entity root = m_PrefabScene ? m_PrefabScene->GetEntityByUUID(m_PrefabRootUUID) : Entity();
			if (root)
				SceneSerializer::SerializeEntityToPrefab(root, m_PrefabEditPath.string());
			return;
		}

		// Always serialize the editor scene - m_ActiveScene is the runtime copy; saving it bakes physics-moved transforms in.
		if (!m_EditorScenePath.empty())
			SerializeScene(m_EditorScene, m_EditorScenePath);
		else
			SaveSceneAs();
	}

	void EditorLayer::SaveSceneAs()
	{
		std::string filepath =
			FileDialogs::SaveFile("Waffle Scene (*.waffle)\0*.waffle\0");
		if (!filepath.empty())
		{
			std::filesystem::path path(filepath);
			m_EditorScene->SetName(path.stem().string());
			SerializeScene(m_EditorScene, filepath);
			m_EditorScenePath = filepath;
			UpdateWindowTitle();
			SaveEditorConfig();
		}
	}

	void EditorLayer::SerializeScene(Ref<Scene> scene,
		const std::filesystem::path& path)
	{
		SceneSerializer serializer(scene);
		if (!serializer.Serialize(path.string()))
			WF_CORE_ERROR("Failed to save scene '{0}'", path.string());
	}

	void EditorLayer::RebuildSceneList()
	{
		std::filesystem::path assetsPath = g_AssetPath;
		if (assetsPath.empty() || !std::filesystem::exists(assetsPath))
			assetsPath = GetActiveAssetDirectory();
		if (assetsPath.empty() || !std::filesystem::exists(assetsPath))
			assetsPath = "Assets";

		// Scan for all .waffle files
		std::vector<std::filesystem::path> found;
		if (std::filesystem::exists(assetsPath))
		{
			for (const auto& entry :
				std::filesystem::recursive_directory_iterator(assetsPath))
			{
				if (entry.is_regular_file() &&
					entry.path().extension() == ".waffle")
					found.push_back(entry.path());
			}
		}
		std::sort(found.begin(), found.end());

		// Keep existing order, append newly discovered scenes at the end
		std::vector<std::filesystem::path> merged;
		for (const auto& existing : m_SceneList)
		{
			std::error_code ec;
			bool stillExists = std::any_of(found.begin(), found.end(),
				[&](const auto& f) {
					return std::filesystem::equivalent(f, existing, ec);
				});
			if (stillExists)
				merged.push_back(existing);
		}
		for (const auto& f : found)
		{
			std::error_code ec;
			bool alreadyIn = std::any_of(merged.begin(), merged.end(),
				[&](const auto& m) {
					return std::filesystem::equivalent(f, m, ec);
				});
			if (!alreadyIn)
				merged.push_back(f);
		}

		m_SceneList = std::move(merged);
	}

	// Project settings persistence
	static std::filesystem::path GetEditorConfigPath()
	{
		std::filesystem::path exeDir = PlatformUtils::GetExecutablePath().parent_path();
		if (!exeDir.empty())
			return exeDir / "editor_config.yaml";
		return "editor_config.yaml";
	}

	void EditorLayer::SaveProjectSettings()
	{
		if (m_ProjectName.empty())
			return;

		std::filesystem::path assetsDir = g_AssetPath;
		if (assetsDir.empty()) assetsDir = GetActiveAssetDirectory();
		if (assetsDir.empty() && !m_ProjectPath.empty()) assetsDir = m_ProjectPath / "Assets";
		if (assetsDir.empty()) assetsDir = "Assets";

		std::string appName = m_ExportAppNameBuffer[0] != '\0'
			? std::string(m_ExportAppNameBuffer) : m_ProjectName;

		RuntimeProjectConfig config;
		config.Name = appName;
		config.IconPath = std::string(m_ExportIconPathBuffer);
		config.GravityY = m_ProjectGravity;
		config.Backend = Renderer::GetAPI() == RendererAPI::API::OpenGL ? "OpenGL" : "Vulkan";
		// Stored project-root-relative so project.wproj stays portable.
		for (const auto& p : m_SceneList)
			config.Scenes.push_back(MakeProjectRelative(p, m_ProjectPath));
		// Post-processing lives on the scene's cameras (CameraComponent).
		WriteRuntimeProjectConfig(assetsDir, config);
	}

	void EditorLayer::SaveEditorConfig()
	{
		std::filesystem::path configPath = GetEditorConfigPath();

		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "EditorConfig" << YAML::Value << YAML::BeginMap;
		if (!m_ProjectPath.empty())
		{
			out << YAML::Key << "LastOpenedProject" << YAML::Value << m_ProjectPath.string();
			// Portable hint: same path relative to the config folder, so a moved install still resolves if the absolute path breaks.
			std::error_code ec;
			std::filesystem::path exeDir = configPath.parent_path();
			std::filesystem::path rel = std::filesystem::relative(m_ProjectPath, exeDir, ec);
			if (!ec && !rel.empty() && rel.native()[0] != '.')
				out << YAML::Key << "LastOpenedProjectRelative" << YAML::Value << rel.string();
		}
		const char* backendName = Renderer::GetAPI() == RendererAPI::API::OpenGL ? "OpenGL" : "Vulkan";
		out << YAML::Key << "Backend" << YAML::Value << backendName;
		out << YAML::Key << "Workspace" << YAML::Value << YAML::BeginMap;
		out << YAML::Key << "AnimationEditor" << YAML::Value << m_ShowAnimationEditor;
		out << YAML::Key << "SpritesheetEditor" << YAML::Value << m_ShowSpritesheetEditor;
		out << YAML::Key << "Settings" << YAML::Value << m_ShowSettingsPanel;
		out << YAML::Key << "TilePalette" << YAML::Value << m_ShowTilePalette;
		out << YAML::Key << "Statistics" << YAML::Value << m_ShowStats;
		out << YAML::Key << "AIDebugger" << YAML::Value << m_ShowAIDebugger;
		out << YAML::EndMap;

		if (!m_EditorScenePath.empty())
		{
			out << YAML::Key << "LastOpenedScene" << YAML::Value << m_EditorScenePath.string();
			// Relative to the project root - moves with the project.
			out << YAML::Key << "LastOpenedSceneRelative" << YAML::Value
				<< MakeProjectRelative(m_EditorScenePath, m_ProjectPath);
		}
		out << YAML::EndMap;
		out << YAML::EndMap;

		std::ofstream fout(configPath);
		fout << out.c_str();

		if (!m_ProjectPath.empty() && ImGui::GetCurrentContext())
		{
			std::filesystem::path iniPath = m_ProjectPath / "imgui.ini";
			ImGui::SaveIniSettingsToDisk(iniPath.string().c_str());
		}
	}

	void EditorLayer::LoadEditorConfig()
	{
		std::filesystem::path configPath = GetEditorConfigPath();
		bool opened = false;
		if (std::filesystem::exists(configPath))
		{
			try
			{
				YAML::Node data = YAML::LoadFile(configPath.string());
				auto cfg = data["EditorConfig"];
				if (cfg)
				{
					if (auto workspace = cfg["Workspace"])
					{
						m_ShowAnimationEditor = workspace["AnimationEditor"].as<bool>(false);
						m_ShowSpritesheetEditor = workspace["SpritesheetEditor"].as<bool>(false);
						m_ShowSettingsPanel = workspace["Settings"].as<bool>(false);
						m_ShowTilePalette = workspace["TilePalette"].as<bool>(false);
						m_ShowStats = workspace["Statistics"].as<bool>(false);
						m_ShowAIDebugger = workspace["AIDebugger"].as<bool>(false);
					}
					std::string lastProjStr = cfg["LastOpenedProject"] ? cfg["LastOpenedProject"].as<std::string>() : "";
					std::string lastSceneStr = cfg["LastOpenedScene"] ? cfg["LastOpenedScene"].as<std::string>() : "";

					// Absolute path wins; if it broke (drive moved, folder renamed), the relative hints keep things working.
					if (!lastProjStr.empty() && !std::filesystem::exists(lastProjStr))
					{
						if (cfg["LastOpenedProjectRelative"])
						{
							std::filesystem::path rel = configPath.parent_path()
								/ cfg["LastOpenedProjectRelative"].as<std::string>();
							if (std::filesystem::exists(rel))
								lastProjStr = rel.string();
						}
					}

					if (!lastProjStr.empty() && std::filesystem::exists(lastProjStr))
					{
						OpenProjectAtPath(lastProjStr);
						opened = true;

						if (!lastSceneStr.empty() && std::filesystem::exists(lastSceneStr))
						{
							OpenScene(lastSceneStr);
						}
						else if (cfg["LastOpenedSceneRelative"])
						{
							std::filesystem::path relScene = ResolveFromProjectRoot(
								cfg["LastOpenedSceneRelative"].as<std::string>(), m_ProjectPath);
							if (std::filesystem::exists(relScene))
								OpenScene(relScene);
						}
					}
				}
			}
			catch (...) {}
		}

		if (!opened)
		{
			std::filesystem::path defaultProj = FindDefaultProjectPath();
			if (!defaultProj.empty())
				OpenProjectAtPath(defaultProj);
		}
	}

	void EditorLayer::SetCurrentProjectAsDefaultTemplate()
	{
		if (m_ProjectPath.empty()) return;
		std::filesystem::path currentPath = m_ProjectPath;
		std::filesystem::path defaultPath = currentPath.parent_path() / "DefaultProject";
		if (!std::filesystem::exists(currentPath)) return;

		SaveScene();
		SaveProjectSettings();

		std::error_code ec;
		std::filesystem::create_directories(defaultPath, ec);
		std::filesystem::copy(currentPath, defaultPath,
			std::filesystem::copy_options::overwrite_existing |
			std::filesystem::copy_options::recursive, ec);

		if (std::filesystem::exists(defaultPath / "Exports"))
			std::filesystem::remove_all(defaultPath / "Exports", ec);

		WF_CORE_INFO("Set current project '{0}' as default template!", m_ProjectName);
	}

	// AI debugger: every running StateMachine in the scene; click a row to select the entity.
	void EditorLayer::UI_AIDebugger()
	{
		if (!ImGui::Begin("AI Debugger", &m_ShowAIDebugger))
		{
			ImGui::End();
			return;
		}

		if (!CSharpScriptEngine::IsRuntimeRunning())
		{
			ImGui::TextDisabled("Enter play mode to inspect running AI.");
			ImGui::End();
			return;
		}

		constexpr int kMaxRows = 128;
		static CSharpScriptEngine::AIDebugRow rows[kMaxRows];
		int count = 0;
		if (!CSharpScriptEngine::GetAIReport(rows, kMaxRows, count) || count == 0)
		{
			ImGui::TextDisabled("No running StateMachines.");
			ImGui::End();
			return;
		}

		if (ImGui::BeginTable("ai_rows", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("Entity");
			ImGui::TableSetupColumn("State");
			ImGui::TableSetupColumn("Time (s)");
			ImGui::TableHeadersRow();

			for (int i = 0; i < count; i++)
			{
				const auto& row = rows[i];
				entt::entity handle = (entt::entity)row.EntityId;
				const char* name = "<invalid>";
				if (m_ActiveScene && m_ActiveScene->GetRegistry().valid(handle)
					&& m_ActiveScene->GetRegistry().all_of<TagComponent>(handle))
					name = m_ActiveScene->GetRegistry().get<TagComponent>(handle).Tag.c_str();

				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::PushID(i);
				if (ImGui::Selectable(name))
					m_SceneHierarchyPanel.SetSelectedEntity(Entity{ handle, m_ActiveScene.get() });
				ImGui::PopID();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.State);
				ImGui::TableNextColumn();
				ImGui::Text("%.2f", row.TimeInState);
			}
			ImGui::EndTable();
		}

		ImGui::End();
	}

	// Backend switch: save everything, relaunch this exe with -backend <name>, close.
	// Selecting the current backend is a no-op; blocked during play mode.
	void EditorLayer::SwitchRenderBackend(const std::string& backend)
	{
		const char* currentBackend = Renderer::GetAPI() == RendererAPI::API::OpenGL ? "OpenGL" : "Vulkan";
		if (backend == currentBackend || m_SceneState != SceneState::Edit)
			return;

		if (m_InPrefabEditMode)
			ClosePrefabEditor(true);

		if (!m_EditorScenePath.empty())
			SaveScene();
		if (!m_ProjectPath.empty())
			SaveProjectSettings();
		SaveEditorConfig();

		// Relaunch with the project path (if any) and the requested backend; the new process
		// reopens the project from the editor config when no path is passed.
		std::filesystem::path exePath = PlatformUtils::GetExecutablePath();

		std::string args = "\"" + exePath.string() + "\"";
		if (!m_ProjectPath.empty())
			args += " \"" + m_ProjectPath.string() + "\"";
		args += " -backend " + backend;

		PlatformUtils::LaunchProcess(exePath, args);

		Application::Get().Close();
	}

	void EditorLayer::UpdateWindowTitle()
	{
		std::string title = "Waffle Editor";
		if (!m_ProjectName.empty())
			title += " - " + m_ProjectName;
		if (!m_EditorScenePath.empty())
			title += " [" + m_EditorScenePath.filename().string() + "]";
		Application::Get().GetWindow().SetTitle(title);
	}

	// Scene play / stop

	void EditorLayer::OnScenePlay()
	{
		if (!m_EditorScene || m_PendingPlayAfterCompile) return;

		ExitColliderEditMode();

		// Play runs the persisted scene, not a prefab being edited - Back saves and returns first.
		if (m_InPrefabEditMode)
		{
			WF_WARN("Exit prefab edit mode (Back) before entering play mode");
			return;
		}

		// Scripts compile on a JobSystem worker; play starts the moment it lands (editor stays responsive).
		if (CSharpScriptEngine::CompileProjectScriptsAsync())
		{
			m_PendingPlayAfterCompile = true;
			return;
		}
		StartPlay();
	}

	void EditorLayer::StartPlay()
	{
		m_SceneState = SceneState::Play;
		UndoManager::SetEnabled(false);
		RebuildSceneList();

		// Determine which index the current scene maps to
		int currentIndex = 0;
		for (int i = 0; i < (int)m_SceneList.size(); i++)
		{
			std::error_code ec;
			if (!m_EditorScenePath.empty() &&
				std::filesystem::equivalent(m_SceneList[i], m_EditorScenePath, ec))
			{
				currentIndex = i;
				break;
			}
		}
		CSharpScriptEngine::SetCurrentSceneIndex(currentIndex);

		m_ActiveScene = Scene::Copy(m_EditorScene);
		m_ActiveScene->SetGravity(m_ProjectGravity);
		m_ActiveScene->OnViewportResize(
			(uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y);
		m_ActiveScene->OnRuntimeStart();
		m_SceneHierarchyPanel.SetContext(m_ActiveScene);
		m_ContentBrowserPanel.SetContext(m_ActiveScene);
	}

	void EditorLayer::OnSceneStop()
	{
		m_SceneState = SceneState::Edit;
		UndoManager::SetEnabled(true);
		m_ActiveScene->OnRuntimeStop();
		m_ActiveScene = m_EditorScene;
		m_SceneHierarchyPanel.SetContext(m_ActiveScene);
		m_ContentBrowserPanel.SetContext(m_ActiveScene);
		m_AnimationEditorPanel.SetContext(m_ActiveScene);
		// Clear the hovered entity - it belongs to the dropped runtime scene; keeping it reads freed memory.
		m_HoveredEntity = Entity();
	}

	// Prefab edit mode: a double-clicked .prefab opens as a temporary scene; Back saves it back to the file, m_EditorScene stays untouched.

	void EditorLayer::OpenPrefabForEditing(const std::filesystem::path& prefabPath)
	{
		if (m_SceneState != SceneState::Edit)
			OnSceneStop();

		if (prefabPath.extension().string() != ".prefab")
			return;

		Ref<Scene> prefabScene = CreateRef<Scene>();
		prefabScene->OnViewportResize(
			(uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y);

		Entity root = SceneSerializer::DeserializePrefabToEntity(
			prefabScene.get(), prefabPath.string());
		if (!root)
		{
			WF_WARN("Could not open prefab '{0}' for editing", prefabPath.filename().string());
			return;
		}

		UndoManager::Reset();
		m_PrefabScene = prefabScene;
		m_PrefabEditPath = prefabPath;
		m_PrefabRootUUID = root.GetUUID();
		m_InPrefabEditMode = true;

		m_ActiveScene = m_PrefabScene;
		m_SceneHierarchyPanel.SetContext(m_ActiveScene);
		m_ContentBrowserPanel.SetContext(m_ActiveScene);
		m_AnimationEditorPanel.SetContext(m_ActiveScene);
		m_HoveredEntity = Entity();

		m_SceneHierarchyPanel.SetPrefabEditMode(true, prefabPath.stem().string(),
			m_EditorScene ? m_EditorScene->GetName() : std::string(),
			[this] { ClosePrefabEditor(true); });

		UpdateWindowTitle();
	}

	void EditorLayer::ClosePrefabEditor(bool save)
	{
		if (!m_InPrefabEditMode)
			return;

		if (save && m_PrefabScene)
		{
			Entity root = m_PrefabScene->GetEntityByUUID(m_PrefabRootUUID);
			if (root)
			{
				SceneSerializer::SerializeEntityToPrefab(root, m_PrefabEditPath.string());
				WF_INFO("Saved prefab '{0}'", m_PrefabEditPath.filename().string());
			}
			else
			{
				WF_CORE_ERROR("Prefab editor: root entity is gone - '{0}' not saved",
					m_PrefabEditPath.filename().string());
			}
		}

		UndoManager::Reset();
		m_InPrefabEditMode = false;
		m_PrefabScenePendingRelease = m_PrefabScene;
		m_PrefabScene = nullptr;
		m_PrefabEditPath.clear();
		m_PrefabRootUUID = 0;

		m_ActiveScene = m_EditorScene;
		m_SceneHierarchyPanel.SetContext(m_ActiveScene);
		m_ContentBrowserPanel.SetContext(m_ActiveScene);
		m_AnimationEditorPanel.SetContext(m_ActiveScene);
		m_HoveredEntity = Entity();

		m_SceneHierarchyPanel.SetPrefabEditMode(false);
		UpdateWindowTitle();
	}

	void EditorLayer::OnScenePause()
	{
		if (m_SceneState == SceneState::Edit) return;
		m_ActiveScene->SetPaused(true);
	}

	void EditorLayer::SetColliderEditMode(bool active, int target)
	{
		m_ColliderEditMode = active;
		if (active)
			m_ColliderEditTarget = (ColliderEditTarget)target;
	}

	void EditorLayer::OnDuplicateEntity()
	{
		if (m_SceneState != SceneState::Edit) return;
		if (Entity sel = m_SceneHierarchyPanel.GetSelectedEntity())
		{
			Entity duplicate = m_EditorScene->DuplicateEntity(sel);
			UndoManager::NotifyEntityCreated(duplicate);
		}
	}

}
