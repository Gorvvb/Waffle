#include "SceneHierarchyPanel.h"

#include "Waffle/Scene/Components.h"
#include "Waffle/Scene/SceneSerializer.h"
#include "Waffle/Renderer/RenderCommand.h"
#include "../UndoManager.h"
#include "Waffle/Utils/PlatformUtils.h"

#include "Waffle/Scripting/CSharpScriptEngine.h"

#include "../EditorTheme.h"

#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>
#include "Waffle/ImGui/ImGuiUtilities.h"
#include "Waffle/ImGui/ImGuiWidgets.h"

#include <glm/gtc/type_ptr.hpp>

namespace Waffle {

	extern std::filesystem::path g_AssetPath;

	SceneHierarchyPanel::SceneHierarchyPanel(const Ref<Scene>& context)
	{
		SetContext(context);
	}

	void SceneHierarchyPanel::SetContext(const Ref<Scene>& context)
	{
		m_Context = context;
		m_SelectionContext = {};
		// Clear a stale m_RenamingEntity or the Delete-key handler stays disabled after a scene switch mid-rename.
		m_RenamingEntity = {};
	}

	void SceneHierarchyPanel::OnImGuiRender()
	{
		ImGui::Begin("Scene Hierarchy");

		if (m_Context)
		{
			if (m_PrefabEditMode)
			{
				// Prefab edit mode banner: Back button + prefab/scene context.
				if (ImGui::Button("< Back"))
				{
					if (m_OnPrefabBack)
						m_OnPrefabBack();
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Save the prefab and return to the scene");

				std::string source = m_PrefabSourceSceneName.empty() ? "Untitled" : m_PrefabSourceSceneName;
				ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.25f, 1.0f), "Editing Prefab: %s", m_PrefabName.c_str());
				ImGui::TextDisabled("Scene: %s  (changes apply on Back / Ctrl+S)", source.c_str());
			}
			else
			{
				std::string sceneName = m_Context->GetName();
				if (sceneName.empty())
					sceneName = "Untitled";
				ImGui::Text("Active Scene: %s", sceneName.c_str());
			}
			ImGui::TextDisabled("Right-click to create objects");
			ImGui::Separator();

			auto view = m_Context->m_Registry.view<TagComponent>();

			// Sort by UUID so the list doesn't reverse after every save/load (registry order flips on deserialize).
			std::vector<entt::entity> roots;
			for (auto entityID : view)
			{
				Entity entity{ entityID, m_Context.get() };
				if (!entity.HasComponent<RelationshipComponent>() || entity.GetComponent<RelationshipComponent>().Parent == 0)
					roots.push_back(entityID);
			}
			std::sort(roots.begin(), roots.end(), [this](entt::entity a, entt::entity b)
				{
					return (uint64_t)m_Context->m_Registry.get<IDComponent>(a).ID
						< (uint64_t)m_Context->m_Registry.get<IDComponent>(b).ID;
				});

			for (auto entityID : roots)
			{
				DrawEntityNode(Entity{ entityID, m_Context.get() });
			}

			// Don't delete while a rename/text edit is in progress - Delete is a text-editing key there
			if (m_SelectionContext && !m_RenamingEntity && !ImGui::IsAnyItemActive() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Delete))
			{
				UndoManager::CaptureBefore(m_SelectionContext);
				m_Context->DestroyEntity(m_SelectionContext);
				UndoManager::CommitSnapshot("");
				m_SelectionContext = {};
			}

			if (ImGui::IsMouseDown(0) && ImGui::IsWindowHovered())
				m_SelectionContext = {};

			// Drop onto empty hierarchy space: entities are unparented; Content Browser prefabs become root entities.
			ImGui::Dummy(ImGui::GetContentRegionAvail());
			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SCENE_HIERARCHY_ENTITY"))
				{
					UUID droppedEntityUUID = *(const UUID*)payload->Data;
					Entity droppedEntity = m_Context->GetEntityByUUID(droppedEntityUUID);
					if (droppedEntity)
						m_Context->UnparentEntity(droppedEntity);
				}
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
				{
					const PathChar* pathStr = (const PathChar*)payload->Data;
					std::filesystem::path path = std::filesystem::path(g_AssetPath) / pathStr;
					std::string ext = path.extension().string();
					for (auto& c : ext) c = (char)tolower(c);
					if (ext == ".prefab")
					{
						Entity instantiated = SceneSerializer::DeserializePrefabToEntity(
							m_Context.get(), path.string());
						if (instantiated)
						{
							m_Context->CreateRuntimePhysicsBody(instantiated); // no-op in edit mode
							UndoManager::NotifyCreatedTree(instantiated);
							m_SelectionContext = instantiated;
						}
					}
				}
				ImGui::EndDragDropTarget();
			}

			// Right-click on a blank space: the Create menu.
			if (ImGui::BeginPopupContextWindow(0, 1 | ImGuiPopupFlags_NoOpenOverItems))
			{
				if (ImGui::MenuItem("Empty Object"))
				{
					m_SelectionContext = m_Context->CreateEntity("Empty Entity");
					UndoManager::NotifyEntityCreated(m_SelectionContext);
				}

				ImGui::Separator();

				if (ImGui::BeginMenu("3D Primitive"))
				{
					// Each primitive is stamped into Assets/Models/Primitives as a real OBJ the first
					// time it is used - a regular asset that serializes, packs and exports like any other.
					// Spawned at the editor camera's focal point so it appears where you are looking.
					auto createPrimitive = [this](const char* name, Mesh::Primitive type)
					{
						std::filesystem::path primitivesDir = std::filesystem::path(g_AssetPath) / "Models" / "Primitives";
						std::error_code ec;
						std::filesystem::create_directories(primitivesDir, ec);
						std::filesystem::path objPath = primitivesDir / (std::string(name) + ".obj");
						if (!std::filesystem::exists(objPath))
							Mesh::CreatePrimitive(type)->SaveObj(objPath);

						m_SelectionContext = m_Context->CreateEntity(name);
						m_SelectionContext.AddComponent<MeshRendererComponent>().MeshPath =
							("Models/Primitives/" + std::string(name) + ".obj");
						if (m_SpawnPointProvider)
							m_SelectionContext.GetComponent<TransformComponent>().Translation = m_SpawnPointProvider();
						UndoManager::NotifyEntityCreated(m_SelectionContext);
					};

					if (ImGui::MenuItem("Cube")) createPrimitive("Cube", Mesh::Primitive::Cube);
					if (ImGui::MenuItem("Sphere")) createPrimitive("Sphere", Mesh::Primitive::Sphere);
					if (ImGui::MenuItem("Cylinder")) createPrimitive("Cylinder", Mesh::Primitive::Cylinder);
					if (ImGui::MenuItem("Capsule")) createPrimitive("Capsule", Mesh::Primitive::Capsule);
					if (ImGui::MenuItem("Plane")) createPrimitive("Plane", Mesh::Primitive::Plane);
					ImGui::EndMenu();
				}

				ImGui::Separator();

				if (ImGui::BeginMenu("UI"))
				{
					if (ImGui::MenuItem("Button"))
					{
						m_SelectionContext = CreateUIElement("UI Button");
						m_SelectionContext.GetComponent<TransformComponent>().Scale = { 240.0f, 64.0f, 1.0f };
						m_SelectionContext.AddComponent<UIButtonComponent>();
					}
					if (ImGui::MenuItem("Text"))
					{
						m_SelectionContext = CreateUIElement("UI Text");
						m_SelectionContext.AddComponent<UITextComponent>();
					}
					if (ImGui::MenuItem("Image"))
					{
						m_SelectionContext = CreateUIElement("UI Image");
						m_SelectionContext.AddComponent<UIImageComponent>();
					}
					if (ImGui::MenuItem("Progress Bar"))
					{
						m_SelectionContext = CreateUIElement("UI Progress Bar");
						m_SelectionContext.GetComponent<TransformComponent>().Scale = { 320.0f, 28.0f, 1.0f };
						m_SelectionContext.AddComponent<UIProgressBarComponent>();
					}
					ImGui::Separator();
					if (ImGui::MenuItem("Canvas"))
					{
						Entity canvas = m_Context->CreateEntity("UI Canvas");
						canvas.AddComponent<UICanvasComponent>();
						m_SelectionContext = canvas;
					}
					ImGui::EndMenu();
				}

				ImGui::Separator();

				if (ImGui::MenuItem("Tilemap"))
				{
					Entity tilemap = m_Context->CreateEntity("Tilemap");
					tilemap.AddComponent<TilemapComponent>();
					m_SelectionContext = tilemap;
				}

				if (ImGui::MenuItem("Particle System"))
				{
					Entity particles = m_Context->CreateEntity("Particle System");
					particles.AddComponent<ParticleSystemComponent>();
					m_SelectionContext = particles;
				}

				ImGui::EndPopup();
			}

			ImGui::End();

			ImGui::Begin("Properties");
			if (m_SelectionContext)
			{
				DrawComponents(m_SelectionContext);
			}
			ImGui::End();
		}
	}

	// Creates a UI element entity: RectTransform + mirrored transform, parented to the scene's UI canvas when one exists.
	Entity SceneHierarchyPanel::CreateUIElement(const std::string& name)
	{
		Entity element = m_Context->CreateEntity(name);
		// CreateEntity already gives every entity a TransformComponent - adding another tripped the duplicate-component assert.
		if (!element.HasComponent<TransformComponent>())
			element.AddComponent<TransformComponent>();
		element.AddComponent<RectTransformComponent>();
		// Scale = element size in canvas pixels.
		element.GetComponent<TransformComponent>().Scale = { 300.0f, 60.0f, 1.0f };

		// Parent to the scene's UI canvas; the first UI element creates the canvas on its own.
		Entity canvas;
		for (auto e : m_Context->GetAllEntitiesWith<UICanvasComponent>())
		{
			Entity candidate{ e, m_Context.Raw() };
			if (candidate.HasComponent<DisabledComponent>())
				continue;
			canvas = candidate;
			break;
		}
		bool canvasCreated = !canvas;
		if (canvasCreated)
		{
			canvas = m_Context->CreateEntity("UI Canvas");
			canvas.AddComponent<UICanvasComponent>();
		}
		m_Context->ParentEntity(element, canvas);

		// A new canvas + its first element undo/redo as one subtree; element alone otherwise.
		if (canvasCreated)
			UndoManager::NotifyCreatedTree(canvas);
		else
			UndoManager::NotifyCreatedTree(element);

		return element;
	}

	void SceneHierarchyPanel::SetSelectedEntity(Entity entity)
	{
		m_SelectionContext = entity;
	}

	void SceneHierarchyPanel::DrawEntityNode(Entity entity)
	{
		auto& tag = entity.GetComponent<TagComponent>().Tag;
		
		bool hasChildren = entity.HasComponent<RelationshipComponent>() && !entity.GetComponent<RelationshipComponent>().Children.empty();
		ImGuiTreeNodeFlags flags = ((m_SelectionContext == entity) ? ImGuiTreeNodeFlags_Selected : 0) | ImGuiTreeNodeFlags_OpenOnArrow;
		flags |= ImGuiTreeNodeFlags_SpanAvailWidth;
		if (!hasChildren)
			flags |= ImGuiTreeNodeFlags_Leaf;

		bool isRenaming = (m_RenamingEntity == entity);
		bool opened = false;

		if (isRenaming)
		{
			ImGui::PushID((void*)(uint64_t)(uint32_t)entity);
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
			if (ImGui::InputText("##TagInlineRename", m_RenameBuffer, sizeof(m_RenameBuffer), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
			{
				std::string newTag = std::string(m_RenameBuffer);
				tag = newTag.empty() ? "Empty Entity" : newTag;
				m_RenamingEntity = {};
			}

			if (ImGui::IsItemDeactivated() && !ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				std::string newTag = std::string(m_RenameBuffer);
				tag = newTag.empty() ? "Empty Entity" : newTag;
				m_RenamingEntity = {};
			}

			if (ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				m_RenamingEntity = {};
			}

			ImGui::PopID();
		}
		else
		{
			opened = ImGui::TreeNodeEx((void*)(uint64_t)(uint32_t)entity, flags, tag.c_str());
		}

		if (!isRenaming && ImGui::IsItemClicked())
		{
			m_SelectionContext = entity;
		}

		if (!isRenaming && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
		{
			m_RenamingEntity = entity;
			memset(m_RenameBuffer, 0, sizeof(m_RenameBuffer));
			std::snprintf(m_RenameBuffer, sizeof(m_RenameBuffer), "%s", tag.c_str());
		}

		// Drag Source
		if (ImGui::BeginDragDropSource())
		{
			UUID uuid = entity.GetUUID();
			ImGui::SetDragDropPayload("SCENE_HIERARCHY_ENTITY", &uuid, sizeof(UUID));
			ImGui::Text("%s", tag.c_str());
			ImGui::EndDragDropSource();
		}

		// Drag Target (Parenting & Assets)
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SCENE_HIERARCHY_ENTITY"))
			{
				UUID droppedEntityUUID = *(const UUID*)payload->Data;
				Entity droppedEntity = m_Context->GetEntityByUUID(droppedEntityUUID);
				if (droppedEntity && droppedEntity != entity)
				{
					m_Context->ParentEntity(droppedEntity, entity);
				}
			}
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
			{
				const PathChar* pathStr = (const PathChar*)payload->Data;
				std::filesystem::path path = std::filesystem::path(g_AssetPath) / pathStr;
				std::string ext = path.extension().string();
				for (auto& c : ext) c = (char)tolower(c);

				if (ext == ".png" || ext == ".jpg" || ext == ".jpeg")
				{
					if (!entity.HasComponent<SpriteRendererComponent>())
						entity.AddComponent<SpriteRendererComponent>();

					auto& src = entity.GetComponent<SpriteRendererComponent>();
					src.Texture = Texture2D::Create(path.string(), src.FilterMode);
				}
				else if (ext == ".cs")
				{
					if (!entity.HasComponent<ScriptComponent>())
						entity.AddComponent<ScriptComponent>();

					auto& sc = entity.GetComponent<ScriptComponent>();
					std::filesystem::path fullPath = std::filesystem::path(g_AssetPath) / path;
					std::filesystem::path relPath = std::filesystem::relative(fullPath, g_AssetPath);
					std::string relStr = relPath.string();
					sc.ScriptPaths.push_back(relStr);

					// Scrape fields so they appear immediately without reload
					CSharpScriptEngine::ScrapeFieldsFromScript(fullPath, relStr, sc);
				}
				else if (ext == ".prefab")
				{
					// Instantiate the prefab as a child of the drop-target entity
					Entity instantiated = SceneSerializer::DeserializePrefabToEntity(
						m_Context.get(), path.string());
					if (instantiated)
					{
						m_Context->CreateRuntimePhysicsBody(instantiated); // no-op in edit mode
						m_Context->ParentEntity(instantiated, entity);
						UndoManager::NotifyCreatedTree(instantiated);
						m_SelectionContext = instantiated;
					}
				}
			}
			ImGui::EndDragDropTarget();
		}

		bool entityDeleted = false;
		bool entityDuplicated = false;
		if (ImGui::BeginPopupContextItem())
		{
			if (ImGui::MenuItem("Rename"))
			{
				m_RenamingEntity = entity;
				memset(m_RenameBuffer, 0, sizeof(m_RenameBuffer));
				std::snprintf(m_RenameBuffer, sizeof(m_RenameBuffer), "%s", tag.c_str());
			}
			if (ImGui::MenuItem("Duplicate Entity"))
				entityDuplicated = true;
			if (ImGui::MenuItem("Save as Prefab"))
			{
				std::string entityName = tag.empty() ? "Entity" : tag;
				std::filesystem::path prefabsDir = g_AssetPath / "Prefabs";
				if (!std::filesystem::exists(prefabsDir))
					std::filesystem::create_directories(prefabsDir);

				std::filesystem::path prefabPath = prefabsDir / (entityName + ".prefab");
				int counter = 1;
				while (std::filesystem::exists(prefabPath))
				{
					prefabPath = prefabsDir / (entityName + std::to_string(counter++) + ".prefab");
				}

				SceneSerializer::SerializeEntityToPrefab(entity, prefabPath.string());
				WF_CORE_INFO("Saved entity '{0}' as prefab '{1}'", entityName, prefabPath.string());
			}
			if (ImGui::MenuItem("Delete Entity"))
				entityDeleted = true;
			ImGui::EndPopup();
		}

		if (opened)
		{
			if (hasChildren)
			{
				auto children = entity.GetComponent<RelationshipComponent>().Children;
				for (auto childUUID : children)
				{
					Entity child = m_Context->GetEntityByUUID(childUUID);
					if (child)
						DrawEntityNode(child);
				}
			}
			ImGui::TreePop();
		}

		if (entityDeleted)
		{
			UndoManager::CaptureBefore(entity);
			m_Context->DestroyEntity(entity);
			UndoManager::CommitSnapshot("");
			if (m_SelectionContext == entity)
				m_SelectionContext = {};
		}

		if (entityDuplicated)
		{
			UndoManager::NotifyEntityCreated(m_Context->DuplicateEntity(entity));
		}
	}

	template<typename T, typename UIFunction>
	static void DrawComponent(const std::string& name, Entity entity, UIFunction uiFunction)
	{
		const ImGuiTreeNodeFlags treeNodeFlags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding;
		if (entity.HasComponent<T>())
		{
			auto& component = entity.GetComponent<T>();
			ImVec2 contentRegionAvailable = ImGui::GetContentRegionAvail();

			ImGuiEx::ScopedStyle framePadding(ImGuiStyleVar_FramePadding, ImVec2{ 4, 4 });
			float lineHeight = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2.0f;

			ImGui::Separator();
			bool open = ImGui::TreeNodeEx((void*)typeid(T).hash_code(), treeNodeFlags, "%s", name.c_str());

			ImGui::SameLine(contentRegionAvailable.x - (lineHeight * 0.5f));
			if (ImGui::Button("+", ImVec2{ lineHeight, lineHeight }))
			{
				ImGui::OpenPopup("ComponentSettings");
			}

			bool removeComponent = false;
			if (ImGui::BeginPopup("ComponentSettings"))
			{
				if (ImGui::MenuItem("Remove Component"))
					removeComponent = true;
				ImGui::EndPopup();
			}

			if (open)
			{
				uiFunction(component);
				ImGui::TreePop();
			}

			if (removeComponent)
			{
				UndoManager::CaptureBefore(entity);
				entity.RemoveComponent<T>();
				UndoManager::Commit(entity);
			}
		}
	}

	void SceneHierarchyPanel::DrawComponents(Entity entity)
	{
		ImVec2 contentRegionAvailable = ImGui::GetContentRegionAvail();

		if (entity.HasComponent<TagComponent>())
		{
			auto& tagComponent = entity.GetComponent<TagComponent>();
			auto& tag = tagComponent.Tag;

			char buffer[256];
			memset(buffer, 0, sizeof(buffer));
			std::snprintf(buffer, sizeof(buffer), "%s", tag.c_str());

			float buttonWidth = 120.0f;
			float labelWidth = 35.0f;
			float dotWidth = 18.0f;
			float tagWidth = contentRegionAvailable.x - labelWidth - buttonWidth - dotWidth - 15.0f;
			if (tagWidth < 50.0f) tagWidth = 50.0f;

			ImGui::Text("Tag");
			ImGui::SameLine();

			// Visibility dot: amber = visible in viewport and game, hollow = hidden; toggles DisabledComponent (the state Lua SetActive controls), so it persists and applies at runtime.
			bool entityHidden = entity.HasComponent<DisabledComponent>();
			ImVec2 dotPos = ImGui::GetCursorScreenPos();
			float dotHeight = ImGui::GetFrameHeight();
			ImGui::PushID("EntityVisibilityDot");
			ImGui::InvisibleButton("##dot", ImVec2(dotWidth, dotHeight));
			bool dotHovered = ImGui::IsItemHovered();
			if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
				m_Context->SetEntityHidden(entity, !entityHidden);

			ImDrawList* dotDrawList = ImGui::GetWindowDrawList();
			ImVec2 dotCenter(dotPos.x + dotWidth * 0.5f, dotPos.y + dotHeight * 0.5f);
			if (!entityHidden)
			{
				dotDrawList->AddCircleFilled(dotCenter, 4.5f, IM_COL32(255, 190, 60, 255));
				dotDrawList->AddCircle(dotCenter, 4.5f, IM_COL32(120, 85, 10, 255));
			}
			else
			{
				dotDrawList->AddCircle(dotCenter, 4.5f, IM_COL32(110, 115, 125, 200));
			}
			if (dotHovered)
			{
				dotDrawList->AddCircle(dotCenter, 7.0f, IM_COL32(255, 255, 255, 60));
				ImGui::SetTooltip(entityHidden
					? "Entity hidden - click to show"
					: "Entity visible - click to hide");
			}
			ImGui::PopID();

			ImGui::SameLine();
			ImGui::PushItemWidth(tagWidth);
			if (ImGui::InputText("##Tag", buffer, sizeof(buffer)))
			{
				tag = std::string(buffer);
				if (tag.empty())
					tag = "Empty Entity";
			}
			ImGui::PopItemWidth();
		}

		ImGui::SameLine(contentRegionAvailable.x - 120.0f);
		if (ImGui::Button("Add Component", ImVec2(120.0f, 0.0f)))
			ImGui::OpenPopup("AddComponent");

		if (ImGui::BeginPopup("AddComponent"))
		{
			DisplayAddComponentEntry<CameraComponent>("Camera");
			DisplayAddComponentEntry<ScriptComponent>("Script");
			DisplayAddComponentEntry<LifetimeComponent>("Lifetime");
			DisplayAddComponentEntry<SpriteRendererComponent>("Sprite Renderer (2D)");
			DisplayAddComponentEntry<CircleRendererComponent>("Circle Renderer (2D)");
			DisplayAddComponentEntry<Rigidbody2DComponent>("Rigidbody (2D)");
			DisplayAddComponentEntry<BoxCollider2DComponent>("Box Collider (2D)");
			DisplayAddComponentEntry<CircleCollider2DComponent>("Circle Collider (2D)");
			DisplayAddComponentEntry<PolygonCollider2DComponent>("Polygon Collider (2D)");
			ImGui::Separator();
			DisplayAddComponentEntry<MeshRendererComponent>("Mesh Renderer (3D)");
			DisplayAddComponentEntry<LightComponent>("Light (3D)");
			DisplayAddComponentEntry<Rigidbody3DComponent>("Rigidbody (3D)");
			DisplayAddComponentEntry<BoxCollider3DComponent>("Box Collider (3D)");
			DisplayAddComponentEntry<SphereCollider3DComponent>("Sphere Collider (3D)");
			DisplayAddComponentEntry<CapsuleCollider3DComponent>("Capsule Collider (3D)");
			DisplayAddComponentEntry<AnimatorComponent>("Animator (2D)");
		ImGui::Separator();
		DisplayAddComponentEntry<UICanvasComponent>("UI Canvas");
		DisplayAddComponentEntry<RectTransformComponent>("UI Rect Transform");
		DisplayAddComponentEntry<UIImageComponent>("UI Image");
		DisplayAddComponentEntry<UITextComponent>("UI Text");
		DisplayAddComponentEntry<UIButtonComponent>("UI Button");
		DisplayAddComponentEntry<UIProgressBarComponent>("UI Progress Bar");
		ImGui::Separator();
		DisplayAddComponentEntry<TilemapComponent>("Tilemap");
		DisplayAddComponentEntry<TilemapColliderComponent>("Tilemap Collider");

			ImGui::EndPopup();
		}

		ImGui::Spacing();

		DrawComponent<TransformComponent>("Transform", entity, [](auto& component)
		{
			UI::DrawVec3Control("Translation", component.Translation);
			glm::vec3 rotation = glm::degrees(component.Rotation);
			UI::DrawVec3Control("Rotation", rotation);
			component.Rotation = glm::radians(rotation);
			UI::DrawVec3Control("Scale", component.Scale, 1.0f);
		});

		DrawComponent<CameraComponent>("Camera", entity, [](auto& component)
		{
			auto& camera = component.Camera;

			UI::BeginPropertyGrid();
			UI::PropertyCheckbox("Primary", component.Primary);

			const char* projectionTypeString[] = { "Perspective", "Orthographic" };
			int currentProjection = (int)camera.GetProjectionType();
			if (UI::PropertyDropdown("Projection", projectionTypeString, 2, &currentProjection))
			{
				camera.SetProjectionType((SceneCamera::ProjectionType)currentProjection);
			}

			if (camera.GetProjectionType() == SceneCamera::ProjectionType::Perspective)
			{
				float verticalFOV = glm::degrees(camera.GetPerspectiveVerticalFOV());
				if (UI::PropertyFloat("Vertical FOV", verticalFOV))
					camera.SetPerspectiveVerticalFOV(glm::radians(verticalFOV));

				float perspectiveNear = camera.GetPerspectiveNearClip();
				if (UI::PropertyFloat("Near", perspectiveNear))
					camera.SetPerspectiveNearClip(perspectiveNear);

				float perspectiveFar = camera.GetPerspectiveFarClip();
				if (UI::PropertyFloat("Far", perspectiveFar))
					camera.SetPerspectiveFarClip(perspectiveFar);
			}

			if (camera.GetProjectionType() == SceneCamera::ProjectionType::Orthograpic)
			{
				float orthoSize = camera.GetOrthographicSize();
				if (UI::PropertyFloat("Size", orthoSize))
					camera.SetOrthographicSize(orthoSize);

				float orthoNear = camera.GetOrthographicNearClip();
				if (UI::PropertyFloat("Near", orthoNear))
					camera.SetOrthographicNearClip(orthoNear);

				float orthoFar = camera.GetOrthographicFarClip();
				if (UI::PropertyFloat("Far", orthoFar))
					camera.SetOrthographicFarClip(orthoFar);

				UI::PropertyCheckbox("Fixed Aspect Ratio", component.FixedAspectRatio);
			}

			UI::DrawColorEdit4("Background Color", component.BackgroundColor);
			UI::EndPropertyGrid();

			ImGui::Text("Background Image (Unfinished)");
			if (component.BackgroundImage)
			{
				if (component.BackgroundFilterMode == TextureFilter::Nearest)
				{
					if (ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest)
						ImGui::GetWindowDrawList()->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest, nullptr);
				}
				else
				{
					if (ImGui::GetPlatformIO().DrawCallback_SetSamplerLinear)
						ImGui::GetWindowDrawList()->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerLinear, nullptr);
				}

				ImGui::ImageButton("##BgTexture", (void*)component.BackgroundImage->GetImGuiTextureId(), ImVec2(100.0f, 100.0f), ImVec2(0, 1), ImVec2(1, 0));

				if (ImGui::GetPlatformIO().DrawCallback_SetSamplerLinear)
					ImGui::GetWindowDrawList()->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerLinear, nullptr);
			}
			else
			{
				ImGui::Button("No Texture##Bg", ImVec2(100.0f, 0.0f));
			}

			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
				{
					const PathChar* path = (const PathChar*)payload->Data;
					std::filesystem::path texturePath = std::filesystem::path(g_AssetPath) / path;
					component.BackgroundImagePath = GetNormalizedAssetPath(texturePath.string());
					component.BackgroundImage = Texture2D::Create(texturePath.string(), component.BackgroundFilterMode);
				}
				ImGui::EndDragDropTarget();
			}

			ImGui::SameLine();
			if (ImGui::Button("Browse##BgImage"))
			{
				std::string filepath = FileDialogs::OpenFile("Texture Files (*.png;*.jpg;*.jpeg)\0*.png;*.jpg;*.jpeg\0All Files (*.*)\0*.*\0");
				if (!filepath.empty())
				{
					component.BackgroundImagePath = GetNormalizedAssetPath(filepath);
					component.BackgroundImage = Texture2D::Create(filepath, component.BackgroundFilterMode);
				}
			}

			if (component.BackgroundImage)
			{
				ImGui::SameLine();
				if (ImGui::Button("Remove Texture##Bg"))
				{
					component.BackgroundImagePath = "";
					component.BackgroundImage = nullptr;
				}
			}

			const char* filterOptions[] = { "Nearest", "Linear" };
			int currentFilterInt = static_cast<int>(component.BackgroundFilterMode);
			UI::BeginPropertyGrid();
			if (UI::PropertyDropdown("Filter Mode", filterOptions, 2, &currentFilterInt))
			{
				component.BackgroundFilterMode = static_cast<Waffle::TextureFilter>(currentFilterInt);
				if (component.BackgroundImage)
					component.BackgroundImage->SetFilter(component.BackgroundFilterMode);
			}
			UI::EndPropertyGrid();

			ImGui::SeparatorText("Post-Processing");
			ImGui::TextDisabled("Applies when this camera renders (primary view)");
			auto& pp = component.PostProcessing;
			UI::BeginPropertyGrid();
			if (UI::PropertyCheckbox("Enable Post Processing", pp.EnablePostProcessing)) {}

			if (pp.EnablePostProcessing)
			{
				if (UI::PropertyCheckbox("Enable Bloom", pp.EnableBloom)) {}
				if (pp.EnableBloom)
				{
					UI::PropertyFloat("Bloom Threshold", pp.BloomThreshold, 0.05f, 0.0f, 2.0f);
					UI::PropertyFloat("Bloom Intensity", pp.BloomIntensity, 0.05f, 0.0f, 5.0f);
					UI::DrawColorEdit3("Bloom Color", pp.BloomColor);
				}

				if (UI::PropertyCheckbox("Enable Vignette", pp.EnableVignette)) {}
				if (pp.EnableVignette)
				{
					UI::PropertyFloat("Vignette Intensity", pp.VignetteIntensity, 0.02f, 0.0f, 1.0f);
					UI::PropertyFloat("Vignette Smoothness", pp.VignetteSmoothness, 0.02f, 0.0f, 1.0f);
					UI::DrawColorEdit3("Vignette Color", pp.VignetteColor);
				}

				if (UI::PropertyCheckbox("Enable Tonemapping", pp.EnableTonemapping)) {}
				UI::PropertyFloat("Exposure", pp.Exposure, 0.05f, 0.1f, 5.0f);
				UI::PropertyFloat("Contrast", pp.Contrast, 0.05f, 0.1f, 3.0f);
				UI::PropertyFloat("Saturation", pp.Saturation, 0.05f, 0.0f, 3.0f);
				UI::DrawColorEdit3("Color Tint", pp.ColorGradingTint);
			}
			UI::EndPropertyGrid();

			ImGui::SeparatorText("Anti-Aliasing");
			ImGui::TextDisabled("MSAA smooths geometry edges when this camera renders");
			UI::BeginPropertyGrid();
			{
				const char* msaaOptions[] = { "Off", "2x MSAA", "4x MSAA", "8x MSAA" };
				const int msaaSampleCounts[] = { 1, 2, 4, 8 };
				int currentMSAA = 0;
				for (int i = 3; i >= 0; i--)
				{
					if (component.MSAASamples <= msaaSampleCounts[i])
					{
						currentMSAA = i;
						break;
					}
				}

				// Snap to what the device actually supports so the label never promises an unsupported count.
				uint32_t maxSamples = RenderCommand::GetMaxSampleCount();
				int supportedOptions = 1;
				for (int i = 3; i >= 0; i--)
				{
					if ((uint32_t)msaaSampleCounts[i] <= maxSamples)
					{
						supportedOptions = i + 1;
						break;
					}
				}

				if (UI::PropertyDropdown("Anti-Aliasing", msaaOptions, supportedOptions, &currentMSAA))
					component.MSAASamples = msaaSampleCounts[currentMSAA];
			}
			UI::EndPropertyGrid();
		});

		DrawComponent<ScriptComponent>("Script", entity, [entity](auto& component)
			{
				if (component.ScriptPaths.empty() && !component.ClassName.empty())
				{
					component.ScriptPaths.push_back(component.ClassName);
				}
				if (component.ScriptPaths.empty())
				{
					component.ScriptPaths.push_back("");
				}

				// Gather .cs files for the dropdown from a cache - this was a full recursive asset-tree walk per entity PER FRAME; refresh every 2 seconds.
				static std::vector<std::filesystem::path> s_ScriptFileCache;
				static float s_ScriptFileCacheAge = 1e9f;
				s_ScriptFileCacheAge += ImGui::GetIO().DeltaTime;
				if (s_ScriptFileCacheAge >= 2.0f && std::filesystem::exists(g_AssetPath))
				{
					s_ScriptFileCacheAge = 0.0f;
					s_ScriptFileCache.clear();
					std::error_code itEc;
					for (auto& entry : std::filesystem::recursive_directory_iterator(g_AssetPath, itEc))
					{
						if (itEc) break;
						if (entry.is_regular_file(itEc) && entry.path().extension() == ".cs")
						{
							s_ScriptFileCache.push_back(std::filesystem::relative(entry.path(), g_AssetPath));
						}
					}
				}
				const std::vector<std::filesystem::path>& luaFiles = s_ScriptFileCache;

				for (size_t i = 0; i < component.ScriptPaths.size(); i++)
				{
					ImGui::PushID((int)i);
					std::string label = "##Script" + std::to_string(i + 1);

					std::string currentScript = component.ScriptPaths[i];
					std::string filenameOnly = currentScript.empty() ? "None (Select .cs Script)" : std::filesystem::path(currentScript).filename().string();

					ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 120.0f);
					if (ImGui::BeginCombo(label.c_str(), filenameOnly.c_str()))
					{
						if (ImGui::Selectable("None", currentScript.empty()))
						{
							component.ScriptPaths[i] = "";
							component.Fields.erase(currentScript);
						}

						for (const auto& luaFile : luaFiles)
						{
							std::string fileStr = luaFile.string();
							std::string nameStr = luaFile.filename().string();
							bool isSelected = (currentScript == fileStr || currentScript == nameStr);
							if (ImGui::Selectable(nameStr.c_str(), isSelected))
							{
								// If the script changed, clear old fields for this slot
								if (fileStr != currentScript)
									component.Fields.erase(currentScript);
								component.ScriptPaths[i] = fileStr;

								// Scrape fields immediately so they show in the inspector before Play
								std::filesystem::path fullPath = std::filesystem::path(g_AssetPath) / fileStr;
								CSharpScriptEngine::ScrapeFieldsFromScript(fullPath, fileStr, component);
							}
							if (isSelected)
								ImGui::SetItemDefaultFocus();
						}
						ImGui::EndCombo();
					}

					if (!currentScript.empty() && ImGui::IsItemHovered())
					{
						ImGui::SetTooltip("%s", currentScript.c_str());
					}

					if (ImGui::BeginDragDropTarget())
					{
						if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
						{
							const PathChar* pathStr = (const PathChar*)payload->Data;
							std::filesystem::path path(pathStr); // relative to the asset root
							if (path.extension() == ".cs")
							{
								// Keep the full asset-relative path - filename alone breaks scripts in subfolders
								std::string relStr = path.string();
								if (relStr != currentScript)
									component.Fields.erase(currentScript);
								component.ScriptPaths[i] = relStr;

								// Scrape fields immediately so they show in the inspector before Play
								std::filesystem::path fullPath = std::filesystem::path(g_AssetPath) / path;
								CSharpScriptEngine::ScrapeFieldsFromScript(fullPath, relStr, component);
							}
						}

						ImGui::EndDragDropTarget();
					}

					ImGui::SameLine();
					if (ImGui::Button("Edit"))
					{
						if (!component.ScriptPaths[i].empty())
						{
							std::filesystem::path fullPath = std::filesystem::path(g_AssetPath) / component.ScriptPaths[i];
							if (!std::filesystem::exists(fullPath) && std::filesystem::exists(g_AssetPath))
							{
								for (auto& entry : std::filesystem::recursive_directory_iterator(g_AssetPath))
								{
									if (entry.is_regular_file() && entry.path().filename() == std::filesystem::path(component.ScriptPaths[i]).filename())
									{
										fullPath = entry.path();
										break;
									}
								}
							}
							PlatformUtils::OpenFileInEditor(fullPath.string());
						}
					}

					ImGui::SameLine();
					if (ImGui::Button("Remove"))
					{
						component.Fields.erase(currentScript);
						component.ScriptPaths.erase(component.ScriptPaths.begin() + i);
						ImGui::PopID();
						break;
					}

					ImGui::PopID();
				}

				if (ImGui::Button("+ Add Another Script"))
				{
					component.ScriptPaths.push_back("");
				}

				// Public Fields
				for (auto& [scriptPath, fieldList] : component.Fields)
				{
					if (fieldList.empty()) continue;

					// Only show fields for scripts still in the ScriptPaths list
					bool scriptStillActive = std::any_of(component.ScriptPaths.begin(), component.ScriptPaths.end(),
						[&scriptPath](const std::string& p) { return p == scriptPath; });
					if (!scriptStillActive) continue;

					ImGui::Spacing();
					ImGui::Separator();
					std::string stem = std::filesystem::path(scriptPath).stem().string();
					ImGui::TextDisabled("%s", stem.c_str());
					ImGui::Spacing();

					// Live instance handle while playing (ScriptHandles is index-aligned with ScriptPaths).
					int scriptIndex = (int)(std::find(component.ScriptPaths.begin(),
						component.ScriptPaths.end(), scriptPath) - component.ScriptPaths.begin());
					if (scriptIndex >= (int)component.ScriptPaths.size())
						scriptIndex = -1;
					int playHandle = -1;
					if (CSharpScriptEngine::IsRuntimeRunning() && scriptIndex >= 0 && scriptIndex < (int)component.ScriptHandles.size())
						playHandle = component.ScriptHandles[scriptIndex];

					for (auto& field : fieldList)
					{
						ImGui::PushID((scriptPath + field.Name).c_str());

						ImGui::Columns(2, nullptr, false);
						ImGui::SetColumnWidth(0, 120.0f);

						// Name cell (with [Tooltip] hint).
						ImGui::Text("%s", field.Name.c_str());
						if (!field.Tooltip.empty() && ImGui::IsItemHovered())
							ImGui::SetTooltip("%s", field.Tooltip.c_str());
						ImGui::NextColumn();
						ImGui::SetNextItemWidth(-1);

						// While playing, script-side values win until edited here.
						ScriptField live;
						if (playHandle >= 0 && CSharpScriptEngine::GetInstanceFieldValue(playHandle, field, live))
							field = live;

						switch (field.Type)
						{
						case ScriptFieldType::Float:
							if (field.HasRange)
								ImGui::SliderFloat("##v", &field.FloatVal, field.RangeMin, field.RangeMax);
							else
								ImGui::DragFloat("##v", &field.FloatVal, 0.1f);
							if (ImGui::IsItemEdited() && playHandle >= 0)
								CSharpScriptEngine::SetInstanceFieldValue(playHandle, field);
							if (ImGui::IsItemDeactivatedAfterEdit()) field.UserModified = true;
							break;
						case ScriptFieldType::Vec2:
							ImGui::DragFloat2("##v", &field.FloatVal, 0.1f);
							if (ImGui::IsItemEdited() && playHandle >= 0)
								CSharpScriptEngine::SetInstanceFieldValue(playHandle, field);
							if (ImGui::IsItemDeactivatedAfterEdit()) field.UserModified = true;
							break;
						case ScriptFieldType::Int:
							ImGui::DragInt("##v", &field.IntVal);
							if (ImGui::IsItemEdited() && playHandle >= 0)
								CSharpScriptEngine::SetInstanceFieldValue(playHandle, field);
							if (ImGui::IsItemDeactivatedAfterEdit()) field.UserModified = true;
							break;
						case ScriptFieldType::Bool:
							ImGui::Checkbox("##v", &field.BoolVal);
							if (ImGui::IsItemEdited() && playHandle >= 0)
								CSharpScriptEngine::SetInstanceFieldValue(playHandle, field);
							if (ImGui::IsItemDeactivatedAfterEdit()) field.UserModified = true;
							break;
						case ScriptFieldType::String:
						{
							char buf[256] = {};
							std::snprintf(buf, sizeof(buf), "%s", field.StringVal.c_str());
							if (ImGui::InputText("##v", buf, sizeof(buf)))
							{
								field.StringVal = buf;
								if (playHandle >= 0)
									CSharpScriptEngine::SetInstanceFieldValue(playHandle, field);
							}
							if (ImGui::IsItemDeactivatedAfterEdit()) field.UserModified = true;
							break;
						}
						}

						ImGui::Columns(1);
						ImGui::PopID();
					}

					// Live AI state (the entity's first StateMachine), shown while playing.
					if (playHandle >= 0)
					{
						std::string aiState;
						float aiTime = 0.0f;
						if (CSharpScriptEngine::GetAIStateName((uint32_t)entity, aiState, aiTime))
						{
							ImGui::Spacing();
							ImGui::TextColored(ImVec4(0.91f, 0.61f, 0.18f, 1.0f), "AI: %s (%.2fs)", aiState.c_str(), aiTime);
						}
					}
				}
			});

		DrawComponent<LifetimeComponent>("Lifetime", entity, [](auto& component)
		{
			ImGui::DragFloat("Lifetime", &component.Lifetime, 0.1f, 0.0f, 1000.0f);
		});

		DrawComponent<SpriteRendererComponent>("Sprite Renderer (2D)", entity, [](auto& component)
		{
			ImGui::ColorEdit4("Color", glm::value_ptr(component.Color));

			if (component.Texture)
			{
				// Pixel art preview: NEAREST sampler for this draw via draw callback (Vulkan ignores the texture's own filter inside ImGui).
				ImDrawList* previewDl = ImGui::GetWindowDrawList();
				if (ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest)
					previewDl->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest, nullptr);
				ImGui::ImageButton("##SpriteTexturePreview", (ImTextureID)component.Texture->GetImGuiTextureId(), { 64, 64 }, { 0, 1 }, { 1, 0 });
				previewDl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
			}
			else
			{
				ImGui::Button("No Texture", { 64, 64 });
			}

			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
				{
					const PathChar* path = (const PathChar*)payload->Data;
					std::filesystem::path texturePath = std::filesystem::path(g_AssetPath) / path;
					std::string dropExt = texturePath.extension().string();
					for (auto& c : dropExt) c = (char)tolower(c);
					if (dropExt == ".glsl")
					{
						// A shader file assigns the sprite's custom shader.
						std::filesystem::path rel = std::filesystem::relative(texturePath, std::filesystem::path(g_AssetPath));
						component.CustomShaderPath = rel.string();
						for (auto& c : component.CustomShaderPath) { if (c == '\\') c = '/'; }
					}
					else
					{
						component.Texture = Texture2D::Create(texturePath.string(), component.FilterMode);
					}
				}
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SPRITESHEET_FRAME_ITEM"))
				{
					// Payload: "absoluteTexturePath|minX,minY,maxX,maxY"
					const char* dataStr = (const char*)payload->Data;
					if (dataStr && payload->DataSize > 1)
					{
						std::string payloadStr(dataStr);
						size_t pipePos = payloadStr.find('|');
						if (pipePos != std::string::npos)
						{
							std::string texPath = payloadStr.substr(0, pipePos);
							if (std::filesystem::exists(texPath))
								component.Texture = Texture2D::Create(texPath, component.FilterMode);
						}
					}
				}
				ImGui::EndDragDropTarget();
			}

			ImGui::SameLine();
			if (ImGui::Button("Browse Texture"))
			{
				std::string filepath = FileDialogs::OpenFile("Texture Files (*.png *.jpg *.jpeg)\0*.png;*.jpg;*.jpeg\0All Files (*.*)\0*.*\0");
				if (!filepath.empty())
				{
					component.Texture = Texture2D::Create(filepath, component.FilterMode);
				}
			}

			if (component.Texture)
			{
				ImGui::SameLine();
				if (ImGui::Button("Remove Texture"))
				{
					component.Texture = nullptr;
				}
			}

			const char* filterOptions[] = { "Nearest", "Linear" };
			const char* currentFilter = filterOptions[static_cast<int>(component.FilterMode)];
			if (ImGui::BeginCombo("Filter Mode", currentFilter))
			{
				for (int i = 0; i < IM_ARRAYSIZE(filterOptions); i++)
				{
					bool isSelected = (currentFilter == filterOptions[i]);
					if (ImGui::Selectable(filterOptions[i], isSelected))
					{
						component.FilterMode = static_cast<TextureFilter>(i);
						if (component.Texture)
							component.Texture->SetFilter(component.FilterMode);
					}

					if (isSelected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			ImGui::DragFloat2("Tiling Factor", glm::value_ptr(component.TilingFactor), 0.1f, 0.0f, 100.0f);
			ImGui::DragInt("Sorting Layer", &component.SortingLayer, 1.0f, -100, 100);
			ImGui::DragInt("Order in Layer", &component.SortingOrder, 1.0f, -1000, 1000);

			const char* aspectStrings[] = { "Stretch", "Fit (keep aspect)", "Fill (crop)" };
			const char* currentAspect = aspectStrings[glm::clamp((int)component.AspectMode, 0, 2)];
			if (ImGui::BeginCombo("Aspect Mode", currentAspect))
			{
				for (int i = 0; i < 3; i++)
				{
					bool isSelected = (currentAspect == aspectStrings[i]);
					if (ImGui::Selectable(aspectStrings[i], isSelected))
						component.AspectMode = (SpriteAspectMode)i;
					if (isSelected)
						ImGui::SetItemDefaultFocus();
				}
			ImGui::EndCombo();
			}

			// Optional custom shader, relative to Assets (e.g. "shaders/MyShader.glsl"); also set by dropping a .glsl on the sprite texture slot above.
			char shaderBuf[256];
			snprintf(shaderBuf, sizeof(shaderBuf), "%s", component.CustomShaderPath.c_str());
			ImGui::InputTextWithHint("##CustomShader", "Custom shader (drop .glsl)", shaderBuf, sizeof(shaderBuf));
			if (ImGui::IsItemDeactivatedAfterEdit())
				component.CustomShaderPath = shaderBuf;
			ImGui::SameLine();
			if (ImGui::Button("X##ClearShader") && !component.CustomShaderPath.empty())
			{
				component.CustomShaderPath.clear();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Clear custom shader");
		});

		DrawComponent<CircleRendererComponent>("Circle Renderer (2D)", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			UI::DrawColorEdit4("Color", component.Color);
			UI::PropertyFloat("Thickness", component.Thickness, 0.025f, 0.0f, 1.0f);
			UI::PropertyFloat("Fade", component.Fade, 0.00025f, 0.0f, 1.0f);
			UI::PropertyInt("Sorting Layer", component.SortingLayer);
			UI::PropertyInt("Order in Layer", component.SortingOrder);
			UI::EndPropertyGrid();
		});

		DrawComponent<UICanvasComponent>("UI Canvas", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			ImGui::DragFloat2("Reference Resolution", glm::value_ptr(component.ReferenceResolution), 1.0f, 1.0f, 7680.0f);
			ImGui::Checkbox("Scale With Screen", &component.ScaleWithScreen);
			UI::EndPropertyGrid();
		});

		DrawComponent<RectTransformComponent>("UI Rect Transform", entity, [](auto& component)
		{
			const char* anchorStrings[] = { "Top Left", "Top Center", "Top Right", "Middle Left", "Middle Center", "Middle Right", "Bottom Left", "Bottom Center", "Bottom Right" };
			UI::BeginPropertyGrid();
			int anchor = (int)component.Anchor;
			if (UI::PropertyDropdown("Anchor", anchorStrings, 9, &anchor))
				component.Anchor = (UIAnchor)anchor;
			ImGui::DragFloat2("Pivot", glm::value_ptr(component.Pivot), 0.01f, 0.0f, 1.0f);
			UI::PropertyInt("Order", component.Order, 1.0f, -1000, 1000);
			UI::EndPropertyGrid();
			ImGui::TextDisabled("Position/size come from the Transform (canvas pixels)");
		});

		DrawComponent<UIImageComponent>("UI Image", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			UI::DrawColorEdit4("Color", component.Color);
			UI::EndPropertyGrid();

			if (component.Texture)
				ImGui::ImageButton("##UIImageTexturePreview", (ImTextureID)component.Texture->GetImGuiTextureId(), { 64, 64 }, { 0, 1 }, { 1, 0 });
			else
				ImGui::Button("No Texture", { 64, 64 });

			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
				{
					const PathChar* path = (const PathChar*)payload->Data;
					std::filesystem::path texturePath = std::filesystem::path(g_AssetPath) / path;
					component.Texture = Texture2D::Create(texturePath.string(), component.FilterMode);
					component.TexturePath = GetNormalizedAssetPath(texturePath.string());
				}
			}
			if (ImGui::BeginDragDropTarget())
				ImGui::EndDragDropTarget();

			ImGui::SameLine();
			if (ImGui::Button("Browse Texture"))
			{
				std::string filepath = FileDialogs::OpenFile("Texture Files (*.png *.jpg *.jpeg)\0*.png;*.jpg;*.jpeg\0All Files (*.*)\0*.*\0");
				if (!filepath.empty())
				{
					component.Texture = Texture2D::Create(filepath, component.FilterMode);
					component.TexturePath = GetNormalizedAssetPath(filepath);
				}
			}

			if (component.Texture)
			{
				ImGui::SameLine();
				if (ImGui::Button("Remove Texture"))
					component.Texture = nullptr;
			}

			const char* uiFilterOptions[] = { "Nearest", "Linear" };
			const char* uiCurrentFilter = uiFilterOptions[static_cast<int>(component.FilterMode)];
			if (ImGui::BeginCombo("Filter Mode", uiCurrentFilter))
			{
				for (int i = 0; i < IM_ARRAYSIZE(uiFilterOptions); i++)
				{
					bool isSelected = (uiCurrentFilter == uiFilterOptions[i]);
					if (ImGui::Selectable(uiFilterOptions[i], isSelected))
					{
						component.FilterMode = static_cast<TextureFilter>(i);
						if (component.Texture)
							component.Texture->SetFilter(component.FilterMode);
					}
					if (isSelected)
						ImGui::SetItemDefaultFocus();
				}
			ImGui::EndCombo();
			}
		});

		DrawComponent<UITextComponent>("UI Text", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			UI::PropertyString("Text", component.Text);
			if (UI::PropertyString("Font Path", component.FontPath))
				component.RuntimeFont = nullptr; // re-resolve next frame
			UI::PropertyFloat("Font Size", component.FontSize, 0.5f, 4.0f, 200.0f);
			UI::DrawColorEdit4("Color", component.Color);
			const char* alignStrings[] = { "Left", "Center", "Right" };
			int align = (int)component.Alignment;
			if (UI::PropertyDropdown("Alignment", alignStrings, 3, &align))
				component.Alignment = (UITextAlignment)align;
			UI::EndPropertyGrid();
		});

		DrawComponent<UIButtonComponent>("UI Button", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			UI::DrawColorEdit4("Color", component.Color);
			UI::DrawColorEdit4("Hover Color", component.HoverColor);
			UI::DrawColorEdit4("Pressed Color", component.PressedColor);
			UI::EndPropertyGrid();

			auto texturePicker = [](const char* name, Ref<Texture2D>& texture, std::string& path)
			{
				ImGui::PushID(name);
				ImGui::TextUnformatted(name);
				if (texture)
					ImGui::ImageButton("##UITex", (ImTextureID)texture->GetImGuiTextureId(), { 48, 48 }, { 0, 1 }, { 1, 0 });
				else
					ImGui::Button("No Texture", { 48, 48 });
				if (ImGui::BeginDragDropTarget())
				{
					if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
					{
						const PathChar* wpath = (const PathChar*)payload->Data;
						std::filesystem::path p = std::filesystem::path(g_AssetPath) / wpath;
						texture = Texture2D::Create(p.string(), TextureFilter::Linear);
						path = GetNormalizedAssetPath(p.string());
					}
				}
				if (ImGui::BeginDragDropTarget())
					ImGui::EndDragDropTarget();
				ImGui::SameLine();
				if (ImGui::Button("Browse"))
				{
					std::string filepath = FileDialogs::OpenFile("Texture Files (*.png *.jpg *.jpeg)\0*.png;*.jpg;*.jpeg\0All Files (*.*)\0*.*\0");
					if (!filepath.empty())
					{
						texture = Texture2D::Create(filepath, TextureFilter::Linear);
						path = GetNormalizedAssetPath(filepath);
					}
				}
				if (texture)
				{
					ImGui::SameLine();
					if (ImGui::Button("Clear"))
						texture = nullptr;
				}
				ImGui::PopID();
			};
			texturePicker("Normal Texture", component.NormalTexture, component.NormalTexturePath);
			texturePicker("Hover Texture", component.HoverTexture, component.HoverTexturePath);
			texturePicker("Pressed Texture", component.PressedTexture, component.PressedTexturePath);

			UI::BeginPropertyGrid();
			UI::PropertyString("Label", component.Label);
			UI::PropertyFloat("Label Size", component.LabelSize, 0.5f, 4.0f, 200.0f);
			UI::DrawColorEdit4("Label Color", component.LabelColor);
			UI::PropertyString("On Click (Lua function)", component.OnClick);
			UI::EndPropertyGrid();
		});

		DrawComponent<UIProgressBarComponent>("UI Progress Bar", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			ImGui::SliderFloat("Value", &component.Value, 0.0f, 1.0f);
			UI::DrawColorEdit4("Background", component.BackgroundColor);
			UI::DrawColorEdit4("Fill", component.FillColor);
			UI::PropertyFloat("Padding", component.Padding, 0.1f, 0.0f, 64.0f);
			UI::EndPropertyGrid();
		});

		DrawComponent<TilemapComponent>("Tilemap", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			UI::PropertyInt("Tile Size (px)", component.TileSize, 1.0f, 4, 1024);
			ImGui::TextDisabled("Tile size = transform scale (per axis)");
			UI::DrawColorEdit4("Tint", component.Tint);
			UI::PropertyInt("Sorting Layer", component.SortingLayer);
			UI::PropertyInt("Order in Layer", component.SortingOrder);
			UI::EndPropertyGrid();

			if (component.TilesetTexture)
				ImGui::Image((ImTextureID)component.TilesetTexture->GetImGuiTextureId(),
					{ 64, 64 }, { 0, 1 }, { 1, 0 });
			else
				ImGui::Button("No Tilesheet", { 64, 64 });

			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
				{
					const PathChar* path = (const PathChar*)payload->Data;
					std::filesystem::path texturePath = std::filesystem::path(g_AssetPath) / path;
					component.TilesetTexture = Texture2D::Create(texturePath.string(), component.FilterMode);
					component.TexturePath = GetNormalizedAssetPath(texturePath.string());
					component.TileCache.clear();
				}
				ImGui::EndDragDropTarget();
			}

			ImGui::SameLine();
			if (ImGui::Button("Browse Tilesheet"))
			{
				std::string filepath = FileDialogs::OpenFile("Texture Files (*.png *.jpg *.jpeg)\0*.png;*.jpg;*.jpeg\0All Files (*.*)\0*.*\0");
				if (!filepath.empty())
				{
					component.TilesetTexture = Texture2D::Create(filepath, component.FilterMode);
					component.TexturePath = GetNormalizedAssetPath(filepath);
					component.TileCache.clear();
				}
			}

			if (component.TilesetTexture)
			{
				ImGui::SameLine();
				if (ImGui::Button("Clear Tiles"))
					component.Tiles.clear();
			}

			const char* tmFilterOptions[] = { "Nearest", "Linear" };
			const char* tmCurrentFilter = tmFilterOptions[glm::clamp((int)component.FilterMode, 0, 1)];
			if (ImGui::BeginCombo("Filter Mode", tmCurrentFilter))
			{
				for (int i = 0; i < 2; i++)
				{
					bool isSelected = (tmCurrentFilter == tmFilterOptions[i]);
					if (ImGui::Selectable(tmFilterOptions[i], isSelected))
					{
						component.FilterMode = static_cast<TextureFilter>(i);
						if (component.TilesetTexture)
							component.TilesetTexture->SetFilter(component.FilterMode);
					}
					if (isSelected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			ImGui::TextDisabled("%zu tiles placed (%dx%d tile sheet)",
				component.Tiles.size(), component.TileColumns(), component.TileRows());
			ImGui::TextDisabled("Paint in the viewport with the Tile Palette");
		});

		DrawComponent<TilemapColliderComponent>("Tilemap Collider", entity, [this](auto& component)
		{
			Entity selected = m_SelectionContext;
			int solidCount = (int)component.SolidTileIndices.size();
			ImGui::TextDisabled("%d solid tile type(s) - merged into box", solidCount);
			ImGui::TextDisabled("colliders (greedy) when the game starts");

			UI::BeginPropertyGrid();
			UI::PropertyFloat("Friction", component.Friction, 0.01f, 0.0f, 2.0f);
			UI::PropertyFloat("Restitution", component.Restitution, 0.01f, 0.0f, 1.0f);
			UI::EndPropertyGrid();

			ImGui::TextDisabled("Walls/obstacles: Friction 0 so falling");
			ImGui::TextDisabled("bodies slide instead of sticking");

			if (selected && selected.HasComponent<TilemapComponent>())
			{
				ImGui::Spacing();
				if (UI::GhostButton("Clear Solid Set", ImVec2(-1.0f, 24.0f)))
					component.SolidTileIndices.clear();
				ImGui::TextDisabled("Mark tiles as solid in the Tile Palette");
			}
		});

		DrawComponent<Rigidbody2DComponent>("Rigidbody (2D)", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			const char* bodyTypeStrings[] = { "Static", "Dynamic", "Kinematic" };
			int currentBodyType = (int)component.Type;
			if (UI::PropertyDropdown("Body Type", bodyTypeStrings, 3, &currentBodyType))
			{
				component.Type = (Rigidbody2DComponent::BodyType)currentBodyType;
			}

			UI::PropertyCheckbox("Fixed Rotation", component.FixedRotation);
			UI::PropertyFloat("Mass", component.Mass, 0.1f, 0.01f, 1000.0f);
			UI::EndPropertyGrid();
		});

		DrawComponent<BoxCollider2DComponent>("Box Collider (2D)", entity, [&](auto& component)
		{
			// Unity-style visual editing: toggles the viewport gizmo onto the collider (Translate = offset, Scale = size).
			{
				bool editing = m_IsEditingCollider && m_IsEditingCollider((int)ColliderEditTarget::Box);
				if (ImGui::Button(editing ? "Editing Collider (click to stop)" : "Edit Collider"))
				{
					if (m_SetEditingCollider)
						m_SetEditingCollider((int)ColliderEditTarget::Box, !editing);
				}
				ImGui::Separator();
			}

			UI::BeginPropertyGrid();
			UI::PropertyFloat("Offset X", component.Offset.x, 0.05f);
			UI::PropertyFloat("Offset Y", component.Offset.y, 0.05f);
			UI::PropertyFloat("Size X", component.Size.x, 0.05f);
			UI::PropertyFloat("Size Y", component.Size.y, 0.05f);
			UI::PropertyCheckbox("Is Trigger", component.IsTrigger);
			UI::PropertyFloat("Density", component.Density, 0.01f, 0.0f, 5.0f);
			UI::PropertyFloat("Friction", component.Friction, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution", component.Restitution, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution Thresh.", component.RestitutionThreshold, 0.01f, 0.0f);
			UI::EndPropertyGrid();
		});

		DrawComponent<CircleCollider2DComponent>("Circle Collider (2D)", entity, [&](auto& component)
		{
			{
				bool editing = m_IsEditingCollider && m_IsEditingCollider((int)ColliderEditTarget::Circle);
				if (ImGui::Button(editing ? "Editing Collider (click to stop)" : "Edit Collider"))
				{
					if (m_SetEditingCollider)
						m_SetEditingCollider((int)ColliderEditTarget::Circle, !editing);
				}
				ImGui::Separator();
			}

			UI::BeginPropertyGrid();
			UI::PropertyFloat("Offset X", component.Offset.x, 0.05f);
			UI::PropertyFloat("Offset Y", component.Offset.y, 0.05f);
			UI::PropertyFloat("Radius", component.Radius, 0.05f);
			UI::PropertyCheckbox("Is Trigger", component.IsTrigger);
			UI::PropertyFloat("Density", component.Density, 0.01f, 0.0f, 5.0f);
			UI::PropertyFloat("Friction", component.Friction, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution", component.Restitution, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution Thresh.", component.RestitutionThreshold, 0.01f, 0.0f);
			UI::EndPropertyGrid();
		});

		DrawComponent<PolygonCollider2DComponent>("Polygon Collider (2D)", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			UI::PropertyFloat("Offset X", component.Offset.x, 0.05f);
			UI::PropertyFloat("Offset Y", component.Offset.y, 0.05f);
			UI::PropertyCheckbox("Is Trigger", component.IsTrigger);
			UI::PropertyFloat("Density", component.Density, 0.01f, 0.0f, 5.0f);
			UI::PropertyFloat("Friction", component.Friction, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution", component.Restitution, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution Thresh.", component.RestitutionThreshold, 0.01f, 0.0f);
			UI::EndPropertyGrid();

			ImGui::Text("Vertices Count: %zu", component.Vertices.size());
			if (ImGui::Button("Add Vertex"))
				component.Vertices.push_back({ 0.0f, 0.0f });
		});

		DrawComponent<MeshRendererComponent>("Mesh Renderer (3D)", entity, [](auto& component)
		{
			// Mesh preview / drop target: drop an .obj from the Content Browser (or an image for albedo).
			if (component.MeshHandle && component.MeshHandle->IsValid())
			{
				ImGui::Text("Mesh: %s", component.MeshPath.c_str());
				ImGui::TextDisabled("%d verts, %d tris",
					(int)component.MeshHandle->GetVertices().size(), (int)component.MeshHandle->GetIndices().size() / 3);
			}
			else
			{
				ImGui::Button("No Mesh", { 64.0f, 64.0f });
				if (!component.MeshPath.empty())
					ImGui::TextDisabled("(failed to load: %s)", component.MeshPath.c_str());
			}

			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
				{
					const PathChar* path = (const PathChar*)payload->Data;
					std::filesystem::path dropped = std::filesystem::path(g_AssetPath) / path;
					std::string dropExt = dropped.extension().string();
					for (auto& c : dropExt) c = (char)tolower(c);
					std::filesystem::path rel = std::filesystem::relative(dropped, std::filesystem::path(g_AssetPath));
					std::string relStr = rel.string();
					for (auto& c : relStr) { if (c == '\\') c = '/'; }

					if (dropExt == ".obj")
					{
						component.MeshPath = relStr;
						component.MeshHandle = nullptr; // lazy-loaded from MeshPath on the next draw
					}
					else
					{
						component.TexturePath = relStr;
						component.Texture = Texture2D::Create(dropped.string(), component.FilterMode);
					}
				}
				ImGui::EndDragDropTarget();
			}

			// Material map picker: thumbnail / content-browser drop / file dialog / clear.
			// Same pattern as the UIButton texture picker; textures get the component's filter mode.
			auto mapPicker = [&component](const char* name, Ref<Texture2D>& texture, std::string& path)
			{
				ImGui::PushID(name);
				ImGui::TextUnformatted(name);
				if (texture)
					ImGui::ImageButton("##MapTex", (ImTextureID)texture->GetImGuiTextureId(), { 48, 48 }, { 0, 1 }, { 1, 0 });
				else
					ImGui::Button("No Texture", { 48, 48 });
				if (ImGui::BeginDragDropTarget())
				{
					if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
					{
						const PathChar* wpath = (const PathChar*)payload->Data;
						std::filesystem::path p = std::filesystem::path(g_AssetPath) / wpath;
						texture = Texture2D::Create(p.string(), component.FilterMode);
						path = GetNormalizedAssetPath(p.string());
					}
					ImGui::EndDragDropTarget();
				}
				ImGui::SameLine();
				if (ImGui::Button("Browse"))
				{
					std::string filepath = FileDialogs::OpenFile("Texture Files (*.png *.jpg *.jpeg)\0*.png;*.jpg;*.jpeg\0All Files (*.*)\0*.*\0");
					if (!filepath.empty())
					{
						texture = Texture2D::Create(filepath, component.FilterMode);
						path = GetNormalizedAssetPath(filepath);
					}
				}
				if (texture)
				{
					ImGui::SameLine();
					if (ImGui::Button("Clear"))
					{
						texture = nullptr;
						path.clear();
					}
				}
				ImGui::PopID();
			};

			ImGui::TextDisabled("Albedo texture + color (multiplied together)");
			mapPicker("Albedo", component.Texture, component.TexturePath);

			ImGui::SeparatorText("PBR Material");
			ImGui::TextDisabled("Metallic/roughness workflow; an ORM map multiplies the factors");
			mapPicker("Normal Map", component.NormalTexture, component.NormalTexturePath);
			mapPicker("ORM Map", component.ORMTexture, component.ORMTexturePath);
			mapPicker("Emissive Map", component.EmissiveTexture, component.EmissiveTexturePath);

			UI::BeginPropertyGrid();
			UI::DrawColorEdit4("Albedo Color", component.Color);
			UI::PropertyFloat("Metallic", component.Metallic, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Roughness", component.Roughness, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("AO", component.AOFactor, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Normal Scale", component.NormalScale, 0.05f, 0.0f, 4.0f);
			UI::DrawColorEdit3("Emissive Color", component.EmissiveColor);
			UI::PropertyFloat("Emissive Strength", component.EmissiveStrength, 0.1f, 0.0f, 16.0f);
			UI::EndPropertyGrid();

			UI::BeginPropertyGrid();
			const char* filterModeStrings[] = { "Nearest", "Linear" };
			int currentFilter = (int)component.FilterMode;
			if (UI::PropertyDropdown("Filter Mode", filterModeStrings, 2, &currentFilter))
			{
				component.FilterMode = (TextureFilter)currentFilter;
				// Recreate every assigned map so the new filtering applies to all of them.
				if (component.Texture)
					component.Texture = Texture2D::Create(component.Texture->GetPath(), component.FilterMode);
				if (component.NormalTexture)
					component.NormalTexture = Texture2D::Create(component.NormalTexture->GetPath(), component.FilterMode);
				if (component.ORMTexture)
					component.ORMTexture = Texture2D::Create(component.ORMTexture->GetPath(), component.FilterMode);
				if (component.EmissiveTexture)
					component.EmissiveTexture = Texture2D::Create(component.EmissiveTexture->GetPath(), component.FilterMode);
			}
			UI::PropertyFloat("Tiling X", component.TilingFactor.x, 0.1f);
			UI::PropertyFloat("Tiling Y", component.TilingFactor.y, 0.1f);
			UI::EndPropertyGrid();
		});

		DrawComponent<LightComponent>("Light (3D)", entity, [](auto& component)
		{
			auto tooltip = [](const char* text)
			{
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", text);
			};
			const bool isDirectional = component.Type == LightComponent::LightType::Directional;

			UI::BeginPropertyGrid();
			const char* lightTypeStrings[] = { "Directional", "Point", "Spot" };
			int currentLightType = (int)component.Type;
			if (UI::PropertyDropdown("Type", lightTypeStrings, 3, &currentLightType))
			{
				auto newType = (LightComponent::LightType)currentLightType;
				// Carry the per-type default when the intensity has not been tuned yet.
				if (component.Intensity == LightComponent::DefaultIntensity(component.Type))
					component.Intensity = LightComponent::DefaultIntensity(newType);
				component.Type = newType;
			}
			tooltip("Directional: parallel rays set by the entity's rotation.\n"
					"Point: shines in every direction from the entity's position.\n"
					"Spot: a cone pointing along the entity's forward (-Z) axis.");

			UI::DrawColorEdit3("Color", component.Color);
			tooltip("Light color.");

			if (isDirectional)
			{
				UI::PropertyFloat("Intensity", component.Intensity, 0.02f, 0.0f, 100.0f);
				tooltip("Brightness of the light. 1.0 shows a white surface facing it at full\n"
						"brightness; higher values roll off smoothly instead of clipping.");
			}
			else
			{
				UI::PropertyFloat("Intensity", component.Intensity, 0.25f, 0.0f, 100000.0f);
				tooltip("Brightness 1 unit away from the light. Falls off with the inverse square\n"
						"of the distance: 2 units away is 4x dimmer, 3 units away 9x.");
				UI::PropertyFloat("Range", component.Range, 0.25f, 0.5f, 500.0f);
				tooltip("Distance at which the light has faded to zero.\n"
						"Drawn as a wire sphere (point) or cone (spot) while the light is selected.");
			}

			if (component.Type == LightComponent::LightType::Spot)
			{
				UI::PropertyFloat("Inner Cone", component.InnerConeAngleDeg, 0.5f, 1.0f, 89.0f);
				tooltip("Angle (degrees) of the fully lit center of the cone.");
				UI::PropertyFloat("Outer Cone", component.OuterConeAngleDeg, 0.5f, 1.0f, 89.0f);
				tooltip("Angle (degrees) at which the light has faded out completely.");
				component.OuterConeAngleDeg = glm::max(component.OuterConeAngleDeg, component.InnerConeAngleDeg);
			}
			UI::EndPropertyGrid();
		});

		DrawComponent<Rigidbody3DComponent>("Rigidbody (3D)", entity, [](auto& component)
		{
			UI::BeginPropertyGrid();
			const char* bodyTypeStrings3D[] = { "Static", "Dynamic", "Kinematic" };
			int currentBodyType3D = (int)component.Type;
			if (UI::PropertyDropdown("Body Type", bodyTypeStrings3D, 3, &currentBodyType3D))
			{
				component.Type = (Rigidbody3DComponent::BodyType)currentBodyType3D;
			}

			UI::PropertyCheckbox("Fixed Rotation", component.FixedRotation);
			UI::PropertyFloat("Mass", component.Mass, 0.1f, 0.01f, 1000.0f);
			UI::PropertyFloat("Linear Damping", component.LinearDamping, 0.01f, 0.0f, 10.0f);
			UI::PropertyFloat("Angular Damping", component.AngularDamping, 0.01f, 0.0f, 10.0f);
			UI::EndPropertyGrid();
		});

		DrawComponent<BoxCollider3DComponent>("Box Collider (3D)", entity, [](auto& component)
		{
			UI::DrawVec3Control("Offset", component.Offset);
			UI::DrawVec3Control("Half Size", component.HalfSize);
			UI::BeginPropertyGrid();
			UI::PropertyCheckbox("Is Trigger", component.IsTrigger);
			UI::PropertyFloat("Density", component.Density, 0.01f, 0.0f, 5.0f);
			UI::PropertyFloat("Friction", component.Friction, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution", component.Restitution, 0.01f, 0.0f, 1.0f);
			UI::EndPropertyGrid();
		});

		DrawComponent<SphereCollider3DComponent>("Sphere Collider (3D)", entity, [](auto& component)
		{
			UI::DrawVec3Control("Offset", component.Offset);
			UI::BeginPropertyGrid();
			UI::PropertyFloat("Radius", component.Radius, 0.05f);
			UI::PropertyCheckbox("Is Trigger", component.IsTrigger);
			UI::PropertyFloat("Density", component.Density, 0.01f, 0.0f, 5.0f);
			UI::PropertyFloat("Friction", component.Friction, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution", component.Restitution, 0.01f, 0.0f, 1.0f);
			UI::EndPropertyGrid();
		});

		DrawComponent<CapsuleCollider3DComponent>("Capsule Collider (3D)", entity, [](auto& component)
		{
			UI::DrawVec3Control("Offset", component.Offset);
			UI::BeginPropertyGrid();
			UI::PropertyFloat("Radius", component.Radius, 0.05f);
			UI::PropertyFloat("Height", component.Height, 0.05f);
			UI::PropertyCheckbox("Is Trigger", component.IsTrigger);
			UI::PropertyFloat("Density", component.Density, 0.01f, 0.0f, 5.0f);
			UI::PropertyFloat("Friction", component.Friction, 0.01f, 0.0f, 1.0f);
			UI::PropertyFloat("Restitution", component.Restitution, 0.01f, 0.0f, 1.0f);
			UI::EndPropertyGrid();
		});

		DrawComponent<ParticleSystemComponent>("Particle System", entity, [&](auto& component)
		{
			ImGui::DragFloat("Spawn Rate", &component.SpawnRate, 1.0f, 0.0f, 1000.0f, "%.0f/s");
			ImGui::DragFloat("Lifetime Min", &component.LifetimeMin, 0.05f, 0.01f, 60.0f);
			ImGui::DragFloat("Lifetime Max", &component.LifetimeMax, 0.05f, 0.01f, 60.0f);
			ImGui::DragFloat("Speed Min", &component.SpeedMin, 0.1f, 0.0f, 100.0f);
			ImGui::DragFloat("Speed Max", &component.SpeedMax, 0.1f, 0.0f, 100.0f);
			ImGui::DragFloat("Direction", &component.DirectionAngleDeg, 1.0f, -360.0f, 360.0f, "%.0f deg");
			ImGui::DragFloat("Spread", &component.DirectionSpreadDeg, 1.0f, 0.0f, 360.0f, "%.0f deg");
			ImGui::DragFloat("Emission Radius", &component.EmissionRadius, 0.05f, 0.0f, 50.0f);
			ImGui::DragFloat("Gravity Y", &component.GravityY, 0.1f, -100.0f, 100.0f);
			ImGui::ColorEdit4("Color Start", glm::value_ptr(component.ColorStart));
			ImGui::ColorEdit4("Color End", glm::value_ptr(component.ColorEnd));
			ImGui::DragFloat("Size Start", &component.SizeStart, 0.01f, 0.0f, 10.0f);
			ImGui::DragFloat("Size End", &component.SizeEnd, 0.01f, 0.0f, 10.0f);
			ImGui::DragInt("Max Particles", &component.MaxParticles, 8, 1, 10000);
			ImGui::DragInt("Sorting Layer", &component.SortingLayer, 1, -100, 100);
			ImGui::DragInt("Sorting Order", &component.SortingOrder, 1, -10000, 10000);
			ImGui::Text("Alive: %d", (int)component.Particles.size());
			if (ImGui::Button("Burst 64"))
				component.Burst(64, entity.GetComponent<TransformComponent>().Translation);
		});

		DrawComponent<AnimatorComponent>("Animator (2D)", entity, [](auto& component)
		{
			ImGui::Text("Current Clip: %s", component.CurrentClip.c_str());
			ImGui::Text("Frame: %d | Playing: %s", component.CurrentFrameIndex, component.IsPlaying ? "Yes" : "No");
			ImGui::DragFloat2("Frame Pivot", glm::value_ptr(component.FramePivot), 0.01f, 0.0f, 1.0f);
			ImGui::TextDisabled("Aspect = Fit: frames keep native scale, anchored by pivot");

			if (ImGui::Button(component.IsPlaying ? "Pause" : "Play"))
			{
				component.IsPlaying = !component.IsPlaying;
			}
			ImGui::SameLine();
			if (ImGui::Button("Stop"))
			{
				component.Stop();
			}

			ImGui::Separator();
			static char clipNameBuf[64] = "NewClip";
			ImGui::InputText("##NewClipName", clipNameBuf, sizeof(clipNameBuf));
			ImGui::SameLine();
			if (ImGui::Button("Add Clip"))
			{
				std::string name(clipNameBuf);
				if (!name.empty() && component.Clips.find(name) == component.Clips.end())
				{
					AnimationClip clip;
					clip.Name = name;
					component.Clips[name] = clip;
					if (component.CurrentClip.empty())
						component.CurrentClip = name;
				}
			}

			ImGui::Separator();
			std::vector<std::string> clipNames;
			for (auto& [name, clip] : component.Clips) clipNames.push_back(name);

			for (auto& clipName : clipNames)
			{
				auto& clip = component.Clips[clipName];
				bool isCurrent = (component.CurrentClip == clipName);
				std::string headerLabel = clipName + (isCurrent ? " (Active)" : "");
				if (ImGui::TreeNodeEx(headerLabel.c_str(), isCurrent ? ImGuiTreeNodeFlags_Selected : 0))
				{
					if (!isCurrent && ImGui::Button("Make Active Clip"))
					{
						component.Play(clipName);
					}

					ImGui::Text("Texture: %s", clip.TexturePath.empty() ? "None (Drag PNG Here)" : clip.TexturePath.c_str());
					if (ImGui::BeginDragDropTarget())
					{
						if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
						{
							const PathChar* pathStr = (const PathChar*)payload->Data;
							std::filesystem::path path = std::filesystem::path(g_AssetPath) / pathStr;
							std::string ext = path.extension().string();
							for (auto& c : ext) c = (char)tolower(c);
							if (ext == ".png" || ext == ".jpg" || ext == ".jpeg")
							{
								clip.TexturePath = std::filesystem::relative(path, g_AssetPath).string();
								clip.Texture = Texture2D::Create(path.string());
								clip.RefreshSubTextures();
							}
						}
						ImGui::EndDragDropTarget();
					}

					if (ImGui::DragInt("Columns", &clip.Columns, 1.0f, 1, 64)) clip.RefreshSubTextures();
					if (ImGui::DragInt("Rows", &clip.Rows, 1.0f, 1, 64)) clip.RefreshSubTextures();
					if (ImGui::DragInt("Start Frame", &clip.StartFrame, 1.0f, 0, std::max(0, clip.Columns * clip.Rows - 1))) clip.RefreshSubTextures();
					if (ImGui::DragInt("End Frame", &clip.EndFrame, 1.0f, 0, std::max(0, clip.Columns * clip.Rows - 1))) clip.RefreshSubTextures();
					ImGui::DragFloat("FPS", &clip.FPS, 0.5f, 0.1f, 120.0f);
					ImGui::Checkbox("Loop", &clip.Loop);

					if (ImGui::Button("Delete Clip"))
					{
						component.Clips.erase(clipName);
						if (component.CurrentClip == clipName) component.CurrentClip.clear();
					}

					ImGui::TreePop();
				}
			}
		});
	}

	template<typename T>
	void SceneHierarchyPanel::DisplayAddComponentEntry(const std::string& entryName) {
		if (std::is_same_v<T, ScriptComponent>)
		{
			if (ImGui::MenuItem(entryName.c_str()))
			{
				UndoManager::CaptureBefore(m_SelectionContext);
				if (!m_SelectionContext.HasComponent<ScriptComponent>())
					m_SelectionContext.AddComponent<ScriptComponent>();

				auto& sc = m_SelectionContext.GetComponent<ScriptComponent>();
				sc.ScriptPaths.push_back("");
				UndoManager::Commit(m_SelectionContext);
				ImGui::CloseCurrentPopup();
			}
		}
		else if (!m_SelectionContext.HasComponent<T>())
		{
			if (ImGui::MenuItem(entryName.c_str()))
			{
				UndoManager::CaptureBefore(m_SelectionContext);
				m_SelectionContext.AddComponent<T>();

				// UI elements are placed by their RectTransform - add one automatically so a fresh element is immediately visible.
				if constexpr (std::is_same_v<T, UIImageComponent> || std::is_same_v<T, UITextComponent> ||
					std::is_same_v<T, UIButtonComponent> || std::is_same_v<T, UIProgressBarComponent>)
				{
					if (!m_SelectionContext.HasComponent<RectTransformComponent>())
						m_SelectionContext.AddComponent<RectTransformComponent>();
				}

				UndoManager::Commit(m_SelectionContext);
				ImGui::CloseCurrentPopup();
			}
		}
	}
}