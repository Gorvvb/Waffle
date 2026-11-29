#include "wfpch.h"
#include "Scene.h"

#include "Components.h"
#include "Waffle/Scripting/CSharpScriptEngine.h"
#include "Waffle/Audio/AudioEngine.h"
#include "Waffle/Renderer/Renderer2D.h"
#include "Waffle/Renderer/Renderer3D.h"
#include "Waffle/Renderer/UIRenderer.h"
#include "Waffle/Renderer/Shader.h"
#include "Waffle/Math/Math.h"

#include <glm/glm.hpp>

#include "Entity.h"

// Box2D
#include "box2d/b2_world.h"
#include "box2d/b2_body.h"
#include "box2d/b2_fixture.h"
#include "box2d/b2_polygon_shape.h"

#include <set>
#include "box2d/b2_circle_shape.h"

// Jolt 3D physics. Settings defines must match Waffle/vendor/JoltPhysics/premake5.lua
// (mirrored in Waffle/premake5.lua) - they are inline-visible in every including TU.
// Headers include at global scope (Jolt.h first); JPH:: types are used qualified.
#include <Jolt/Jolt.h>

JPH_SUPPRESS_WARNINGS

#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/AllowedDOFs.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/ContactListener.h>

namespace Waffle {

	// One drawable produced by the 2D render gather: sprite, circle or tilemap with its sort keys.
	struct RenderItem
	{
		enum class ItemType { Sprite, Circle, Tilemap, Particles };
		ItemType Type;
		entt::entity EntityID;
		int SortingLayer = 0;
		int SortingOrder = 0;
		float Z = 0.0f;
		glm::mat4 WorldTransform;
		// Persistent tie-breaker: entt iterates in reverse creation order, draws would flip on save/load.
		uint64_t UUID = 0;
	};

	// Resolves a sprite's optional CustomShaderPath (asset-relative, hot-reloaded via ShaderLibrary).
	static Ref<Shader> ResolveCustomShader(const SpriteRendererComponent& src)
	{
		if (src.CustomShaderPath.empty())
			return nullptr;

		std::filesystem::path resolved = ResolveTexturePath(src.CustomShaderPath);
		if (resolved.empty())
			return nullptr;

		return ShaderLibrary::Get().Load(resolved.string());
	}

	// --- 3D physics (Jolt) ---------------------------------------------------------------

	namespace
	{
		// Two-layer setup straight from Jolt's HelloWorld: static and dynamic bodies.
		namespace Physics3DLayers
		{
			constexpr JPH::ObjectLayer NON_MOVING = 0;
			constexpr JPH::ObjectLayer MOVING = 1;
			constexpr JPH::ObjectLayer NUM_LAYERS = 2;
		}

		class WaffleBroadPhaseLayerInterface : public JPH::BroadPhaseLayerInterface
		{
		public:
			WaffleBroadPhaseLayerInterface()
			{
				mLayerToBroadPhase[Physics3DLayers::NON_MOVING] = JPH::BroadPhaseLayer(0);
				mLayerToBroadPhase[Physics3DLayers::MOVING] = JPH::BroadPhaseLayer(1);
			}

			JPH::uint GetNumBroadPhaseLayers() const override { return 2; }

			JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
			{
				WF_CORE_ASSERT(inLayer < Physics3DLayers::NUM_LAYERS, "Invalid Jolt object layer");
				return mLayerToBroadPhase[inLayer];
			}

			const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
			{
				return (JPH::BroadPhaseLayer::Type)inLayer == 0 ? "NON_MOVING" : "MOVING";
			}

		private:
			JPH::BroadPhaseLayer mLayerToBroadPhase[Physics3DLayers::NUM_LAYERS]{};
		};

		class WaffleObjectVsBroadPhaseFilter : public JPH::ObjectVsBroadPhaseLayerFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer, JPH::BroadPhaseLayer) const override { return true; }
		};

		class WaffleObjectLayerPairFilter : public JPH::ObjectLayerPairFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer inA, JPH::ObjectLayer inB) const override
			{
				// Static geometry does not collide with other static geometry.
				switch (inA)
				{
				case Physics3DLayers::NON_MOVING: return inB == Physics3DLayers::MOVING;
				case Physics3DLayers::MOVING:     return true;
				default:                          return false;
				}
			}
		};

		// One-time per-process Jolt registration (allocator + factory + types).
		void InitJoltEngine()
		{
			static bool s_Initialized = false;
			if (s_Initialized)
				return;
			JPH::RegisterDefaultAllocator();
			JPH::Factory::sInstance = new JPH::Factory();
			JPH::RegisterTypes();
			s_Initialized = true;
		}

		// Queues collision/trigger events for the C# script engine; drained after each step.
		// Callbacks queue RAW body ids only - Jolt holds body locks during the step, so entity
		// and sensor resolution is deferred to the drain (see CSharpScriptEngine::DrainCollisionEvents).
		class Physics3DContactListener : public JPH::ContactListener
		{
		public:
			void OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2,
				const JPH::ContactManifold&, JPH::ContactSettings&) override
			{
				CSharpScriptEngine::QueuePhysics3DEvent(
					CSharpScriptHost::Contact_CollisionBegin3D, CSharpScriptHost::Contact_TriggerBegin3D,
					inBody1.GetID().GetIndexAndSequenceNumber(), inBody2.GetID().GetIndexAndSequenceNumber());
			}

			void OnContactRemoved(const JPH::SubShapeIDPair& inSubShapePair) override
			{
				CSharpScriptEngine::QueuePhysics3DEvent(
					CSharpScriptHost::Contact_CollisionEnd3D, CSharpScriptHost::Contact_TriggerEnd3D,
					inSubShapePair.GetBody1ID().GetIndexAndSequenceNumber(),
					inSubShapePair.GetBody2ID().GetIndexAndSequenceNumber());
			}
		};
	}

	static b2BodyType Rigid2DTypeToBox2DBody(Rigidbody2DComponent::BodyType bodyType)
	{
		switch (bodyType)
		{
			case Rigidbody2DComponent::BodyType::Static:	return b2BodyType::b2_staticBody;
			case Rigidbody2DComponent::BodyType::Dynamic:	return b2BodyType::b2_dynamicBody;
			case Rigidbody2DComponent::BodyType::Kinematic: return b2BodyType::b2_kinematicBody;
		}

		WF_CORE_ASSERT(false, "Unknown body type!");
		return b2_staticBody;
	}

	Scene::Scene()
	{
	}

	Scene::~Scene()
	{
	}

	template<typename Component>
	static void CopyComponent(entt::registry& dst, entt::registry& src, const std::unordered_map<UUID, entt::entity>& enttMap)
	{
		auto view = src.view<Component>();
		for (auto e : view)
		{
			UUID uuid = src.get<IDComponent>(e).ID;
			WF_CORE_ASSERT(enttMap.find(uuid) != enttMap.end());
			entt::entity dstEnttID = enttMap.at(uuid);

			if constexpr (std::is_empty_v<Component>)
			{
				// Tag components (DisabledComponent): entt yields void for empties - just emplace the tag.
				dst.emplace_or_replace<Component>(dstEnttID);
			}
			else
			{
				auto& component = src.get<Component>(e);
				dst.emplace_or_replace<Component>(dstEnttID, component);
			}
		}
	}

	template<typename Component>
	static void CopyComponentIfExists(Entity dst, Entity src)
	{
		// Tag (empty) components are copied via the registry - AddOrReplaceComponent returns T&.
		if constexpr (!std::is_empty_v<Component>)
		{
			if (src.HasComponent<Component>())
				dst.AddOrReplaceComponent<Component>(src.GetComponent<Component>());
		}
	}

	// entt yields void when emplacing empty components, so DisabledComponent add/remove lives here.
	void Scene::SetEntityHidden(Entity entity, bool hidden)
	{
		if (!entity)
			return;

		if (hidden)
			m_Registry.emplace<DisabledComponent>(entity);
		else
			m_Registry.remove<DisabledComponent>(entity);
	}

	Ref<Scene> Scene::Copy(Ref<Scene> other)
	{
		Ref<Scene> newScene = CreateRef<Scene>();

		newScene->m_Name = other->m_Name;
		newScene->m_ViewportWidth = other->m_ViewportWidth;
		newScene->m_ViewportHeight = other->m_ViewportHeight;

		auto& srcSceneRegistry = other->m_Registry;
		auto& dstSceneRegistry = newScene->m_Registry;
		std::unordered_map<UUID, entt::entity> enttMap;

		// Create entities in new scene
		auto idView = srcSceneRegistry.view<IDComponent>();
		for (auto e : idView)
		{
			UUID uuid = srcSceneRegistry.get<IDComponent>(e).ID;
			const auto& name = srcSceneRegistry.get<TagComponent>(e).Tag;
			Entity newEntity = newScene->CreateEntityWithUUID(uuid, name);
			enttMap[uuid] = (entt::entity)newEntity;
		}

		// Copy components (except IDComponent and TagComponent) - the list lives in Components.h.
#define X(COMP) CopyComponent<COMP>(dstSceneRegistry, srcSceneRegistry, enttMap);
		WF_FOREACH_COMPONENT(X)
#undef X

		// Preserve disabled state in the play-mode copy - dropping it re-enables entities mid-play.
		{
			auto tagView = srcSceneRegistry.view<DisabledComponent>();
			for (auto e : tagView)
			{
				auto it = enttMap.find(srcSceneRegistry.get<IDComponent>(e).ID);
				if (it != enttMap.end())
					dstSceneRegistry.emplace_or_replace<DisabledComponent>(it->second);
			}
		}

		return newScene;
	}

	Entity Scene::CreateEntity(const std::string& name)
	{
		return CreateEntityWithUUID(UUID(), name);
	}

	Entity Scene::CreateEntityWithUUID(UUID uuid, const std::string& name)
	{
		// 0 is the reserved "no id" value - a caller passing it gets a generated one.
		if ((uint64_t)uuid == 0)
			uuid = UUID();

		// A second entity claiming a LIVE UUID gets a fresh one instead of shadowing the first
		// (corrupt/hand-edited scene files must not orphan the original entity; relationships in
		// the file that reference the id keep resolving to its legitimate owner).
		auto existing = m_EntityMap.find(uuid);
		if (existing != m_EntityMap.end() && m_Registry.valid(existing->second))
		{
			UUID replacement = UUID();
			while (m_EntityMap.find(replacement) != m_EntityMap.end())
				replacement = UUID();
			WF_CORE_WARN("Scene: duplicate UUID {0} for entity '{1}' - assigned fresh id {2}",
				(uint64_t)uuid, name.empty() ? "Empty Entity" : name, (uint64_t)replacement);
			uuid = replacement;
		}

		Entity entity = { m_Registry.create(), this };
		entity.AddComponent<IDComponent>(uuid);
		entity.AddComponent<TransformComponent>();
		auto& tag = entity.AddComponent<TagComponent>();
		tag.Tag = name.empty() ? "Empty Entity" : name;
		m_EntityMap[uuid] = (entt::entity)entity;
		return entity;
	}

	Entity Scene::GetEntityByUUID(UUID uuid)
	{
		auto it = m_EntityMap.find(uuid);
		if (it != m_EntityMap.end() && m_Registry.valid(it->second))
			return Entity(it->second, this);

		// Fallback: linear scan (covers entities created outside CreateEntityWithUUID)
		auto view = m_Registry.view<IDComponent>();
		for (auto entity : view)
		{
			if (view.get<IDComponent>(entity).ID == uuid)
			{
				m_EntityMap[uuid] = entity;
				return Entity(entity, this);
			}
		}
		return Entity();
	}

	Entity Scene::GetParent(Entity entity)
	{
		if (!entity || !entity.HasComponent<RelationshipComponent>())
			return Entity();

		UUID parentUUID = entity.GetComponent<RelationshipComponent>().Parent;
		return parentUUID != 0 ? GetEntityByUUID(parentUUID) : Entity();
	}

	glm::mat4 Scene::GetWorldTransform(Entity entity)
	{
		if (!entity || !entity.HasComponent<TransformComponent>())
			return glm::mat4(1.0f);

		glm::mat4 transform = entity.GetComponent<TransformComponent>().GetTransform();

		// Compose with ancestor transforms (depth-limited as a cycle guard)
		Entity parent = GetParent(entity);
		int depth = 0;
		while (parent && parent.HasComponent<TransformComponent>() && depth++ < 64)
		{
			transform = parent.GetComponent<TransformComponent>().GetTransform() * transform;
			parent = GetParent(parent);
		}

		return transform;
	}

	void Scene::ParentEntity(Entity child, Entity parent)
	{
		if (!child || !parent || child == parent)
			return;

		// Cycle detection, depth-capped like GetWorldTransform - a cyclic hierarchy must not hang us.
		Entity currentParent = parent;
		int depth = 0;
		while (currentParent && currentParent.HasComponent<RelationshipComponent>() && depth++ < 64)
		{
			if (currentParent == child)
				return;
			UUID parentUUID = currentParent.GetComponent<RelationshipComponent>().Parent;
			currentParent = parentUUID != 0 ? GetEntityByUUID(parentUUID) : Entity{};
		}

		// Capture the child's world transform so it doesn't visually jump when parented
		glm::mat4 childWorld = GetWorldTransform(child);

		UnparentEntity(child);

		auto& childRel = child.HasComponent<RelationshipComponent>() ? child.GetComponent<RelationshipComponent>() : child.AddComponent<RelationshipComponent>();
		childRel.Parent = parent.GetUUID();

		auto& parentRel = parent.HasComponent<RelationshipComponent>() ? parent.GetComponent<RelationshipComponent>() : parent.AddComponent<RelationshipComponent>();
		parentRel.Children.push_back(child.GetUUID());

		// Convert the child's transform into the parent's local space
		if (child.HasComponent<TransformComponent>() && parent.HasComponent<TransformComponent>())
		{
			glm::mat4 localMatrix = glm::inverse(GetWorldTransform(parent)) * childWorld;
			glm::vec3 translation, rotation, scale;
			if (Math::DecomposeTransform(localMatrix, translation, rotation, scale))
			{
				auto& tc = child.GetComponent<TransformComponent>();
				tc.Translation = translation;
				tc.Rotation = rotation;
				tc.Scale = scale;
			}
		}
	}

	void Scene::UnparentEntity(Entity child)
	{
		if (!child || !child.HasComponent<RelationshipComponent>())
			return;

		auto& childRel = child.GetComponent<RelationshipComponent>();
		if (childRel.Parent != 0)
		{
			// Preserve the child's world transform when it becomes a root entity
			if (child.HasComponent<TransformComponent>())
			{
				glm::vec3 translation, rotation, scale;
				if (Math::DecomposeTransform(GetWorldTransform(child), translation, rotation, scale))
				{
					auto& tc = child.GetComponent<TransformComponent>();
					tc.Translation = translation;
					tc.Rotation = rotation;
					tc.Scale = scale;
				}
			}

			Entity parent = GetEntityByUUID(childRel.Parent);
			if (parent && parent.HasComponent<RelationshipComponent>())
			{
				auto& parentRel = parent.GetComponent<RelationshipComponent>();
				auto it = std::find(parentRel.Children.begin(), parentRel.Children.end(), child.GetUUID());
				if (it != parentRel.Children.end())
					parentRel.Children.erase(it);
			}
			childRel.Parent = 0;
		}
	}

	void Scene::DestroyEntity(Entity entity)
	{
		UnparentEntity(entity);
		if (entity.HasComponent<RelationshipComponent>())
		{
			auto children = entity.GetComponent<RelationshipComponent>().Children;
			for (auto childUUID : children)
			{
				Entity child = GetEntityByUUID(childUUID);
				if (child)
					UnparentEntity(child);
			}
		}

		// Remove the runtime physics body so it doesn't keep simulating (and leaking)
		if (m_PhysicsWorld && entity.HasComponent<Rigidbody2DComponent>())
		{
			auto& rb2d = entity.GetComponent<Rigidbody2DComponent>();
			if (rb2d.RuntimeBody)
			{
				b2Body* body = (b2Body*)rb2d.RuntimeBody;
				m_BodyEntityMap.erase(body);
				m_PhysicsWorld->DestroyBody(body);
				rb2d.RuntimeBody = nullptr;
			}
		}

		if (m_Physics3DWorld && entity.HasComponent<Rigidbody3DComponent>())
		{
			auto& rb3d = entity.GetComponent<Rigidbody3DComponent>();
			if (rb3d.RuntimeBody)
			{
				JPH::BodyID bodyID((uint32_t)(uintptr_t)rb3d.RuntimeBody);
				m_Body3DEntityMap.erase(bodyID.GetIndexAndSequenceNumber());
				JPH::BodyInterface& bodyInterface = m_Physics3DWorld->GetBodyInterface();
				bodyInterface.RemoveBody(bodyID);
				bodyInterface.DestroyBody(bodyID);
				rb3d.RuntimeBody = nullptr;
			}
		}

		if (entity.HasComponent<IDComponent>())
			m_EntityMap.erase(entity.GetComponent<IDComponent>().ID);
		m_Registry.destroy(entity);
	}

	void Scene::OnRuntimeStart()
	{
		m_IsRunning = true;
		// Stop -> start on the same scene must not replay leftover time as catch-up physics steps.
		m_PhysicsAccumulator = 0.0f;
		m_PhysicsWorld = new b2World({ 0.0f, m_Gravity.y });
		m_BodyEntityMap.clear();

		auto view = m_Registry.view<Rigidbody2DComponent>();
		for (auto e : view)
		{
			// Stale pointers may survive from a previous run (the world was deleted)
			view.get<Rigidbody2DComponent>(e).RuntimeBody = nullptr;
			CreateRuntimePhysicsBody(Entity{ e, this });
		}

		// Tilemap colliders: merge solid tiles into a few large static fixtures (greedy rectangle merge).
		{
			auto tmView = m_Registry.view<TilemapComponent, TilemapColliderComponent>(entt::exclude<DisabledComponent>);
			for (auto e : tmView)
			{
				auto [tm, col] = tmView.get<TilemapComponent, TilemapColliderComponent>(e);

				std::set<int> solidTiles(col.SolidTileIndices.begin(), col.SolidTileIndices.end());

				// Tile size = entity scale (per axis).
				glm::vec2 origin(0.0f);
				glm::vec2 T(1.0f, 1.0f);
				{
					glm::mat4 xf = GetWorldTransform(Entity{ e, this });
					origin = { xf[3].x, xf[3].y };
					T = { glm::length(xf[0]), glm::length(xf[1]) };
				}
				if (solidTiles.empty() || !tm.TilesetTexture || T.x <= 0.0f || T.y <= 0.0f) continue;
				auto isSolid = [&](int x, int y) -> bool
				{
					auto it = tm.Tiles.find({ x, y });
					return it != tm.Tiles.end() && solidTiles.count(it->second) > 0;
				};

				b2BodyDef bodyDef;
				bodyDef.type = b2_staticBody;
				bodyDef.position.Set(origin.x, origin.y);
				b2Body* body = m_PhysicsWorld->CreateBody(&bodyDef);

				// Register the body so Lua raycasts/collision events resolve tilemap hits to this entity.
				m_BodyEntityMap[body] = (uint32_t)e;

				std::set<std::pair<int, int>> consumed;
				for (auto& [cell, tileIdx] : tm.Tiles)
				{
					const int x = cell.first, y = cell.second;
					if (consumed.count({ x, y }) || !isSolid(x, y)) continue;

					// Grow right, then up, while the whole strip stays solid.
					int w = 1;
					while (isSolid(x + w, y) && !consumed.count({ x + w, y })) w++;
					int h = 1;
					bool grow = true;
					while (grow)
					{
						for (int i = 0; i < w; i++)
							if (!isSolid(x + i, y + h) || consumed.count({ x + i, y + h }))
							{
								grow = false; break;
							}
						if (grow) h++;
					}

					for (int yy = 0; yy < h; yy++)
						for (int xx = 0; xx < w; xx++)
							consumed.insert({ x + xx, y + yy });

					b2PolygonShape shape;
					shape.SetAsBox(w * T.x * 0.5f, h * T.y * 0.5f,
						b2Vec2((x + w * 0.5f) * T.x, (y + h * 0.5f) * T.y), 0.0f);
					b2FixtureDef fixtureDef;
					fixtureDef.shape = &shape;
					fixtureDef.density = 0.0f;
					fixtureDef.friction = col.Friction;
					fixtureDef.restitution = col.Restitution;
					body->CreateFixture(&fixtureDef);
				}

				col.RuntimeBody = body;
			}
		}

		// 3D physics (Jolt)
		InitJoltEngine();
		if (m_Physics3DWorld)
		{
			// Stale pointers may survive from a previous run (the world was deleted).
			auto view = m_Registry.view<Rigidbody3DComponent>();
			for (auto e : view)
				view.get<Rigidbody3DComponent>(e).RuntimeBody = nullptr;
			delete m_Physics3DWorld;
			m_Physics3DWorld = nullptr;
		}
		m_Body3DEntityMap.clear();

		{
			static WaffleBroadPhaseLayerInterface s_BroadPhaseLayerInterface;
			static WaffleObjectVsBroadPhaseFilter s_ObjectVsBroadPhaseFilter;
			static WaffleObjectLayerPairFilter s_ObjectLayerPairFilter;

			m_Physics3DWorld = new JPH::PhysicsSystem();
			m_Physics3DWorld->Init(1024, 0, 1024 * 4, 1024,
				s_BroadPhaseLayerInterface, s_ObjectVsBroadPhaseFilter, s_ObjectLayerPairFilter);
			m_Physics3DWorld->SetGravity(JPH::Vec3(m_Gravity.x, m_Gravity.y, m_Gravity.z));
			m_Physics3DListener = new Physics3DContactListener();
			m_Physics3DWorld->SetContactListener(m_Physics3DListener);
		}

		{
			auto view = m_Registry.view<Rigidbody3DComponent>();
			for (auto e : view)
			{
				view.get<Rigidbody3DComponent>(e).RuntimeBody = nullptr;
				CreateRuntimePhysicsBody3D(Entity{ e, this });
			}
		}

		// Bulk body creation - only needs to happen once per runtime start.
		m_Physics3DWorld->OptimizeBroadPhase();

		CSharpScriptEngine::OnRuntimeStart(this);
	}

	// Creates the Box2D body + fixtures; safe for mid-runtime spawns, no-op if no world or body exists.
	void Scene::CreateRuntimePhysicsBody(Entity entity)
	{
		if (!m_PhysicsWorld || !entity || !entity.HasComponent<Rigidbody2DComponent>() || !entity.HasComponent<TransformComponent>())
			return;

		auto& rb2d = entity.GetComponent<Rigidbody2DComponent>();
		if (rb2d.RuntimeBody)
			return;

		auto& transform = entity.GetComponent<TransformComponent>();

		// Physics operates in world space, so parented bodies start at their world transform
		glm::vec3 worldTranslation = transform.Translation;
		glm::vec3 worldRotation = transform.Rotation;
		glm::vec3 worldScale = transform.Scale; // fall back to local if decompose fails
		Math::DecomposeTransform(GetWorldTransform(entity), worldTranslation, worldRotation, worldScale);

		b2BodyDef bodyDef;
		bodyDef.type = Rigid2DTypeToBox2DBody(rb2d.Type);
		bodyDef.position.Set(worldTranslation.x, worldTranslation.y);
		bodyDef.angle = worldRotation.z;
		b2Body* body = m_PhysicsWorld->CreateBody(&bodyDef);
		body->SetFixedRotation(rb2d.FixedRotation);
		rb2d.RuntimeBody = body;
		m_BodyEntityMap[body] = (uint32_t)(entt::entity)entity;

			if (entity.HasComponent<BoxCollider2DComponent>())
			{
				auto& bc2d = entity.GetComponent<BoxCollider2DComponent>();

				b2PolygonShape boxShape;
				boxShape.SetAsBox(bc2d.Size.x * worldScale.x, bc2d.Size.y * worldScale.y, b2Vec2(bc2d.Offset.x, bc2d.Offset.y), 0.0f);

				b2FixtureDef fixtureDef;
				fixtureDef.shape = &boxShape;
				fixtureDef.density = bc2d.Density > 0.0f ? bc2d.Density : 1.0f;
				fixtureDef.friction = bc2d.Friction;
				fixtureDef.restitution = bc2d.Restitution;
				fixtureDef.restitutionThreshold = bc2d.RestitutionThreshold;
				fixtureDef.isSensor = bc2d.IsTrigger;
				body->CreateFixture(&fixtureDef);
			}

			if (entity.HasComponent<CircleCollider2DComponent>())
			{
				auto& cc2d = entity.GetComponent<CircleCollider2DComponent>();

				b2CircleShape circleShape;
				circleShape.m_p.Set(cc2d.Offset.x, cc2d.Offset.y);
				circleShape.m_radius = worldScale.x * cc2d.Radius;

				b2FixtureDef fixtureDef;
				fixtureDef.shape = &circleShape;
				fixtureDef.density = cc2d.Density > 0.0f ? cc2d.Density : 1.0f;
				fixtureDef.friction = cc2d.Friction;
				fixtureDef.restitution = cc2d.Restitution;
				fixtureDef.restitutionThreshold = cc2d.RestitutionThreshold;
				fixtureDef.isSensor = cc2d.IsTrigger;
				body->CreateFixture(&fixtureDef);
			}

			if (entity.HasComponent<PolygonCollider2DComponent>())
			{
				auto& pc2d = entity.GetComponent<PolygonCollider2DComponent>();

				if (pc2d.Vertices.size() >= 3)
				{
					b2PolygonShape polyShape;
					std::vector<b2Vec2> b2Verts(pc2d.Vertices.size());
					for (size_t i = 0; i < pc2d.Vertices.size(); ++i)
					{
						b2Verts[i].Set(pc2d.Vertices[i].x * worldScale.x + pc2d.Offset.x, pc2d.Vertices[i].y * worldScale.y + pc2d.Offset.y);
					}
					polyShape.Set(b2Verts.data(), (int32)b2Verts.size());

					b2FixtureDef fixtureDef;
					fixtureDef.shape = &polyShape;
					fixtureDef.density = pc2d.Density > 0.0f ? pc2d.Density : 1.0f;
					fixtureDef.friction = pc2d.Friction;
					fixtureDef.restitution = pc2d.Restitution;
					fixtureDef.restitutionThreshold = pc2d.RestitutionThreshold;
					fixtureDef.isSensor = pc2d.IsTrigger;
					body->CreateFixture(&fixtureDef);
				}
			}

			if (body->GetFixtureList() == nullptr && rb2d.Type == Rigidbody2DComponent::BodyType::Dynamic)
			{
				b2PolygonShape boxShape;
				boxShape.SetAsBox(worldScale.x * 0.5f, worldScale.y * 0.5f);

				b2FixtureDef fixtureDef;
				fixtureDef.shape = &boxShape;
				fixtureDef.density = 1.0f;
				fixtureDef.friction = 0.5f;
				body->CreateFixture(&fixtureDef);
			}

			// Apply mass after all fixtures so Box2D doesn't overwrite it
			if (rb2d.Type == Rigidbody2DComponent::BodyType::Dynamic && rb2d.Mass > 0.0f)
			{
				b2MassData massData = body->GetMassData();
				massData.mass = rb2d.Mass;
				body->SetMassData(&massData);
			}
	}

	// Creates the Jolt body/shapes; safe for mid-runtime spawns, no-op if no world or body exists.
	void Scene::CreateRuntimePhysicsBody3D(Entity entity)
	{
		if (!m_Physics3DWorld || !entity || !entity.HasComponent<Rigidbody3DComponent>() || !entity.HasComponent<TransformComponent>())
			return;

		auto& rb3d = entity.GetComponent<Rigidbody3DComponent>();
		if (rb3d.RuntimeBody)
			return;

		auto& transform = entity.GetComponent<TransformComponent>();

		// Physics operates in world space, so parented bodies start at their world transform.
		glm::vec3 worldTranslation, worldRotation, worldScale;
		worldTranslation = transform.Translation;
		worldRotation = transform.Rotation;
		worldScale = transform.Scale; // fall back to local if decompose fails
		Math::DecomposeTransform(GetWorldTransform(entity), worldTranslation, worldRotation, worldScale);
		for (int i = 0; i < 3; i++)
			worldScale[i] = glm::max(worldScale[i], 0.001f);
		const float averageScale = (worldScale.x + worldScale.y + worldScale.z) / 3.0f;

		// One body per rigidbody: every collider present becomes a translated sub-shape.
		// Friction/restitution/sensor are body-level in Jolt - taken from the first collider.
		//
		// IMPORTANT: shapes must be HEAP objects held by Refs. CompoundShapeSettings::AddShape
		// stores an OWNING RefConst - if a STACK settings object is passed, the compound's
		// Release() eventually calls `delete` on the stack address (heap corruption).
		JPH::Array<JPH::Ref<JPH::Shape>> subShapes;
		JPH::StaticCompoundShapeSettings shapeSettings; // only consumed when several colliders combine
		int shapeCount = 0;
		float friction = 0.5f;
		float restitution = 0.0f;
		bool isTrigger = false;

		if (entity.HasComponent<BoxCollider3DComponent>())
		{
			auto& box = entity.GetComponent<BoxCollider3DComponent>();
			subShapes.push_back(new JPH::BoxShape(JPH::Vec3(
				box.HalfSize.x * worldScale.x, box.HalfSize.y * worldScale.y, box.HalfSize.z * worldScale.z)));
			shapeSettings.AddShape(JPH::Vec3(
				box.Offset.x * worldScale.x, box.Offset.y * worldScale.y, box.Offset.z * worldScale.z),
				JPH::Quat::sIdentity(), subShapes.back().GetPtr());
			friction = box.Friction;
			restitution = box.Restitution;
			isTrigger |= box.IsTrigger;
			shapeCount++;
		}
		if (entity.HasComponent<SphereCollider3DComponent>())
		{
			auto& sphere = entity.GetComponent<SphereCollider3DComponent>();
			subShapes.push_back(new JPH::SphereShape(sphere.Radius * averageScale));
			shapeSettings.AddShape(JPH::Vec3(
				sphere.Offset.x * worldScale.x, sphere.Offset.y * worldScale.y, sphere.Offset.z * worldScale.z),
				JPH::Quat::sIdentity(), subShapes.back().GetPtr());
			if (shapeCount == 0)
			{
				friction = sphere.Friction;
				restitution = sphere.Restitution;
			}
			isTrigger |= sphere.IsTrigger;
			shapeCount++;
		}
		if (entity.HasComponent<CapsuleCollider3DComponent>())
		{
			auto& capsule = entity.GetComponent<CapsuleCollider3DComponent>();
			subShapes.push_back(new JPH::CapsuleShape(capsule.Height * 0.5f * averageScale, capsule.Radius * averageScale));
			shapeSettings.AddShape(JPH::Vec3(
				capsule.Offset.x * worldScale.x, capsule.Offset.y * worldScale.y, capsule.Offset.z * worldScale.z),
				JPH::Quat::sIdentity(), subShapes.back().GetPtr());
			if (shapeCount == 0)
			{
				friction = capsule.Friction;
				restitution = capsule.Restitution;
			}
			isTrigger |= capsule.IsTrigger;
			shapeCount++;
		}

		// The body's shape: the single collider directly, a compound of all of them, or a
		// default box from the transform scale when no collider is present (mirrors 2D).
		JPH::Ref<JPH::Shape> bodyShape;
		if (shapeCount == 1)
			bodyShape = subShapes.front();
		else if (shapeCount > 1)
			bodyShape = shapeSettings.Create().Get();
		else
			bodyShape = new JPH::BoxShape(JPH::Vec3(
				0.5f * worldScale.x, 0.5f * worldScale.y, 0.5f * worldScale.z));

		JPH::EMotionType motionType = JPH::EMotionType::Static;
		JPH::ObjectLayer objectLayer = Physics3DLayers::NON_MOVING;
		switch (rb3d.Type)
		{
		case Rigidbody3DComponent::BodyType::Dynamic:
			motionType = JPH::EMotionType::Dynamic;
			objectLayer = Physics3DLayers::MOVING;
			break;
		case Rigidbody3DComponent::BodyType::Kinematic:
			motionType = JPH::EMotionType::Kinematic;
			objectLayer = Physics3DLayers::MOVING;
			break;
		default:
			break;
		}

		const glm::quat rotationQuat(worldRotation);
		JPH::BodyCreationSettings settings(bodyShape.GetPtr(),
			JPH::RVec3(worldTranslation.x, worldTranslation.y, worldTranslation.z),
			JPH::Quat(rotationQuat.x, rotationQuat.y, rotationQuat.z, rotationQuat.w),
			motionType, objectLayer);

		settings.mFriction = friction;
		settings.mRestitution = restitution;
		settings.mIsSensor = isTrigger;
		settings.mLinearDamping = rb3d.LinearDamping;
		settings.mAngularDamping = rb3d.AngularDamping;
		if (rb3d.FixedRotation)
			settings.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ;
		if (rb3d.Type == Rigidbody3DComponent::BodyType::Dynamic && rb3d.Mass > 0.0f)
		{
			settings.mMassPropertiesOverride.mMass = rb3d.Mass;
			settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
		}

		JPH::BodyInterface& bodyInterface = m_Physics3DWorld->GetBodyInterface();
		JPH::BodyID bodyID = bodyInterface.CreateAndAddBody(settings,
			(rb3d.Type == Rigidbody3DComponent::BodyType::Static) ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);

		rb3d.RuntimeBody = (void*)(uintptr_t)bodyID.GetIndexAndSequenceNumber();
		m_Body3DEntityMap[bodyID.GetIndexAndSequenceNumber()] = (uint32_t)(entt::entity)entity;
	}

	// True when the body is a sensor (trigger volume). Only valid OUTSIDE the physics step.
	bool Scene::Body3DIsSensor(Scene* scene, uint32_t rawBodyID)
	{
		JPH::PhysicsSystem* system = scene->GetPhysics3DWorld();
		if (!system)
			return false;
		JPH::BodyLockRead lock(system->GetBodyLockInterface(), JPH::BodyID(rawBodyID));
		if (!lock.SucceededAndIsInBroadPhase())
			return false;
		return lock.GetBody().IsSensor();
	}

	// Jolt closest-hit raycast in world space; false when nothing was hit within maxDistance.
	bool Scene::Physics3DRaycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
		uint32_t& outEntityID, glm::vec3& outHitPoint, glm::vec3& outNormal)
	{
		outEntityID = std::numeric_limits<uint32_t>::max();
		outHitPoint = glm::vec3(0.0f);
		outNormal = glm::vec3(0.0f, 1.0f, 0.0f);
		if (!m_Physics3DWorld)
			return false;

		JPH::RRayCast ray(
			JPH::RVec3(origin.x, origin.y, origin.z),
			JPH::Vec3(direction.x, direction.y, direction.z) * maxDistance);

		JPH::RayCastResult hit;
		if (!m_Physics3DWorld->GetNarrowPhaseQuery().CastRay(ray, hit))
			return false;

		JPH::RVec3 hitPosition = ray.mOrigin + ray.mDirection * hit.mFraction;
		outHitPoint = glm::vec3(hitPosition.GetX(), hitPosition.GetY(), hitPosition.GetZ());

		JPH::BodyLockRead lock(m_Physics3DWorld->GetBodyLockInterface(), hit.mBodyID);
		if (lock.SucceededAndIsInBroadPhase())
		{
			const JPH::Body& body = lock.GetBody();
			JPH::Vec3 normal = body.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, hitPosition);
			outNormal = glm::vec3(normal.GetX(), normal.GetY(), normal.GetZ());

			auto it = m_Body3DEntityMap.find(hit.mBodyID.GetIndexAndSequenceNumber());
			if (it != m_Body3DEntityMap.end())
				outEntityID = it->second;
		}
		return true;
	}

	void Scene::OnRuntimeStop()
	{
		m_IsRunning = false;


		CSharpScriptEngine::OnRuntimeStop(this);
		AudioEngine::StopAllSounds();

		// Tilemap collider bodies are scene-owned static bodies.
		{
			auto tmView = m_Registry.view<TilemapColliderComponent>();
			for (auto e : tmView)
			{
				auto& col = tmView.get<TilemapColliderComponent>(e);
				if (col.RuntimeBody && m_PhysicsWorld)
				{
					m_PhysicsWorld->DestroyBody((b2Body*)col.RuntimeBody);
					col.RuntimeBody = nullptr;
				}
			}
		}

		delete m_PhysicsWorld;
		m_PhysicsWorld = nullptr;

		// 3D physics (Jolt): release the world, then wipe the stale body pointers.
		delete m_Physics3DListener;
		m_Physics3DListener = nullptr;
		delete m_Physics3DWorld;
		m_Physics3DWorld = nullptr;
		m_Body3DEntityMap.clear();
		{
			auto view = m_Registry.view<Rigidbody3DComponent>();
			for (auto e : view)
				view.get<Rigidbody3DComponent>(e).RuntimeBody = nullptr;
		}
	}

	int Scene::OnUpdateRuntime(Timestep ts)
	{
		bool isStepFrame = m_IsPaused && (m_StepFrames > 0);

		if (!m_IsPaused || m_StepFrames > 0)
		{
			if (isStepFrame)
			{
				AudioEngine::ResumeAllSounds();
			}

			if (m_StepFrames > 0)
				m_StepFrames--;

				// Update scripts
				{
				CSharpScriptEngine::OnRuntimeUpdate(this, ts);

				}

			// Lifetime - collect first, then destroy, so the view isn't invalidated mid-iteration.
			{
				static std::vector<Entity> expired; // reused scratch (main thread only)
				expired.clear();
				auto lifetimeView = m_Registry.view<LifetimeComponent>();
				for (auto e : lifetimeView)
				{
					auto& lifetime = lifetimeView.get<LifetimeComponent>(e);
					lifetime.RemainingTime -= ts;
					if (lifetime.RemainingTime <= 0.0f)
						expired.push_back(Entity{ e, this });
				}
				for (auto entity : expired)
					DestroyEntity(entity);
			}

					// Physics
					if (m_PhysicsWorld || m_Physics3DWorld)
					{
						const int32_t velocityIterations = 6;
						const int32_t positionIterations = 2;

						m_PhysicsAccumulator += ts;
						if (m_PhysicsAccumulator > 0.2f)
							m_PhysicsAccumulator = 0.2f;

						while (m_PhysicsAccumulator >= m_PhysicsFixedStep)
						{
							// Snapshot the pre-step body state for render interpolation (see sync below).
							{
								auto rbView = m_Registry.view<Rigidbody2DComponent>();
								for (auto pe : rbView)
								{
									auto& prb = rbView.get<Rigidbody2DComponent>(pe);
									b2Body* pb = (b2Body*)prb.RuntimeBody;
									if (pb)
									{
										prb.RuntimePrevPosition = { pb->GetPosition().x, pb->GetPosition().y };
										prb.RuntimePrevAngle = pb->GetAngle();
										prb.RuntimePrevValid = true;
									}
								}
							}
							if (m_Physics3DWorld)
							{
								auto rb3DView = m_Registry.view<Rigidbody3DComponent>();
								for (auto pe : rb3DView)
								{
									auto& prb = rb3DView.get<Rigidbody3DComponent>(pe);
									if (!prb.RuntimeBody)
										continue;
									JPH::BodyLockRead lock(m_Physics3DWorld->GetBodyLockInterface(),
										JPH::BodyID((uint32_t)(uintptr_t)prb.RuntimeBody));
									if (!lock.SucceededAndIsInBroadPhase())
										continue;
									const JPH::Body& body = lock.GetBody();
									JPH::RVec3 pos = body.GetPosition();
									JPH::Quat rot = body.GetRotation();
									prb.RuntimePrevPosition = { pos.GetX(), pos.GetY(), pos.GetZ() };
									glm::quat quat(rot.GetW(), rot.GetX(), rot.GetY(), rot.GetZ());
									prb.RuntimePrevRotation = glm::eulerAngles(quat);
									prb.RuntimePrevValid = true;
								}
							}

							m_PhysicsWorld->Step(m_PhysicsFixedStep, velocityIterations, positionIterations);

							if (m_Physics3DWorld)
							{
								JPH::TempAllocatorMalloc tempAllocator;
								// NOTE: the default ctor leaves the job system uninitialized - Init is required.
								JPH::JobSystemSingleThreaded jobSystem(1024);
								m_Physics3DWorld->Update(m_PhysicsFixedStep, 1, &tempAllocator, &jobSystem);
							}

							m_PhysicsAccumulator -= m_PhysicsFixedStep;

							// Dispatch collision/trigger Lua callbacks AFTER the step - queued during Step, never inside it.
							CSharpScriptEngine::DrainCollisionEvents(this);
						}
					}

				auto view = m_Registry.view<Rigidbody2DComponent>();
				for (auto e : view)
				{
					Entity entity = { e, this };
					// The hierarchy panel allows removing Transform from a rigidbody - don't crash the sync.
					if (!entity.HasComponent<TransformComponent>())
						continue;
					auto& transform = entity.GetComponent<TransformComponent>();
					auto& rb2d = entity.GetComponent<Rigidbody2DComponent>();

					b2Body* body = (b2Body*)rb2d.RuntimeBody;
					if (!body)
					{
						if (!m_PhysicsWorld)
							continue;
						// Spawned mid-runtime (e.g. prefab from a script) - create the body now, don't crash.
						CreateRuntimePhysicsBody(entity);
						body = (b2Body*)rb2d.RuntimeBody;
						if (!body)
							continue;
					}

					const auto& position = body->GetPosition();

					// Interpolate prev->current physics by the accumulator fraction so render lands between fixed steps.
					b2Vec2 renderPos = position;
					float renderAngle = body->GetAngle();
					if (rb2d.RuntimePrevValid && m_PhysicsFixedStep > 0.0f)
					{
						float alpha = glm::clamp(m_PhysicsAccumulator / m_PhysicsFixedStep, 0.0f, 1.0f);
						renderPos.x = rb2d.RuntimePrevPosition.x + (position.x - rb2d.RuntimePrevPosition.x) * alpha;
						renderPos.y = rb2d.RuntimePrevPosition.y + (position.y - rb2d.RuntimePrevPosition.y) * alpha;
						renderAngle = rb2d.RuntimePrevAngle + (body->GetAngle() - rb2d.RuntimePrevAngle) * alpha;
					}

					// Physics reports world-space transforms; convert back to parent-relative local space.
					Entity parent = GetParent(entity);
					if (parent && parent.HasComponent<TransformComponent>())
					{
						glm::mat4 parentWorld = GetWorldTransform(parent);
						glm::mat4 world = GetWorldTransform(entity);
						glm::vec3 worldPos = { renderPos.x, renderPos.y, world[3].z };
						glm::vec3 localPos = glm::vec3(glm::inverse(parentWorld) * glm::vec4(worldPos, 1.0f));

						glm::vec3 pTrans, pRot, pScale;
						if (!Math::DecomposeTransform(parentWorld, pTrans, pRot, pScale))
							pRot = glm::vec3(0.0f);

						transform.Translation.x = localPos.x;
						transform.Translation.y = localPos.y;
						transform.Rotation.z = renderAngle - pRot.z;
					}
					else
					{
						transform.Translation.x = renderPos.x;
						transform.Translation.y = renderPos.y;
						transform.Rotation.z = renderAngle;
					}
				}

				// 3D physics sync: write Jolt body transforms back (full translation + rotation).
				auto view3D = m_Registry.view<Rigidbody3DComponent>();
				for (auto e : view3D)
				{
					Entity entity = { e, this };
					// The hierarchy panel allows removing Transform from a rigidbody - don't crash the sync.
					if (!entity.HasComponent<TransformComponent>())
						continue;
					auto& transform = entity.GetComponent<TransformComponent>();
					auto& rb3d = entity.GetComponent<Rigidbody3DComponent>();

					if (!rb3d.RuntimeBody)
					{
						if (!m_Physics3DWorld)
							continue;
						// Spawned mid-runtime (e.g. prefab from a script) - create the body now, don't crash.
						CreateRuntimePhysicsBody3D(entity);
						if (!rb3d.RuntimeBody)
							continue;
					}

					JPH::BodyLockRead lock(m_Physics3DWorld->GetBodyLockInterface(),
						JPH::BodyID((uint32_t)(uintptr_t)rb3d.RuntimeBody));
					if (!lock.SucceededAndIsInBroadPhase())
						continue;
					const JPH::Body& body = lock.GetBody();
					JPH::RVec3 pos = body.GetPosition();
					JPH::Quat rot = body.GetRotation();
					glm::quat quat(rot.GetW(), rot.GetX(), rot.GetY(), rot.GetZ());
					glm::vec3 currentRotation = glm::eulerAngles(quat);
					glm::vec3 renderPosition(pos.GetX(), pos.GetY(), pos.GetZ());
					glm::vec3 renderRotation = currentRotation;

					// Interpolate prev->current physics by the accumulator fraction so render lands between fixed steps.
					if (rb3d.RuntimePrevValid && m_PhysicsFixedStep > 0.0f)
					{
						float alpha = glm::clamp(m_PhysicsAccumulator / m_PhysicsFixedStep, 0.0f, 1.0f);
						renderPosition = rb3d.RuntimePrevPosition + (renderPosition - rb3d.RuntimePrevPosition) * alpha;
						for (int axis = 0; axis < 3; axis++)
						{
							// Euler angles wrap at +-pi - take the shortest path, like the 2D angle lerp.
							float delta = currentRotation[axis] - rb3d.RuntimePrevRotation[axis];
							if (delta > glm::pi<float>())
								delta -= glm::two_pi<float>();
							else if (delta < -glm::pi<float>())
								delta += glm::two_pi<float>();
							renderRotation[axis] = rb3d.RuntimePrevRotation[axis] + delta * alpha;
						}
					}

					// Physics reports world-space transforms; convert back to parent-relative local space.
					Entity parent = GetParent(entity);
					if (parent && parent.HasComponent<TransformComponent>())
					{
						glm::mat4 parentWorld = GetWorldTransform(parent);
						glm::vec3 localPosition = glm::vec3(glm::inverse(parentWorld) * glm::vec4(renderPosition, 1.0f));

						glm::vec3 pTrans, pRot, pScale;
						if (!Math::DecomposeTransform(parentWorld, pTrans, pRot, pScale))
							pRot = glm::vec3(0.0f);

						transform.Translation = localPosition;
						transform.Rotation = renderRotation - pRot;
					}
					else
					{
						transform.Translation = renderPosition;
						transform.Rotation = renderRotation;
					}
				}

				// Advance ALL animators here, not in the render loop - the render pass runs even while paused.
				{
					auto animatorView = m_Registry.view<AnimatorComponent>(entt::exclude<DisabledComponent>);
					for (auto e : animatorView)
						animatorView.get<AnimatorComponent>(e).Update(ts);
				}

				// Particle systems advance with gameplay (paused = frozen effects).
				{
					auto psView = m_Registry.view<TransformComponent, ParticleSystemComponent>(entt::exclude<DisabledComponent>);
					for (auto e : psView)
						psView.get<ParticleSystemComponent>(e).Update(ts, glm::vec3(GetWorldTransform(Entity{ e, this })[3]));
				}

				// Button hover/click bookkeeping runs with gameplay, not while paused.
				UIRenderer::UpdateUIInteraction(this);
		}

		// Render 2D - always runs regardless of pause state
		Camera* mainCamera = nullptr;
		glm::mat4 cameraTransform;
		CameraComponent* mainCameraComp = nullptr;
		{
			// A disabled camera must not drive rendering - exclude DisabledComponent like the render passes.
			auto view = m_Registry.view<TransformComponent, CameraComponent>(entt::exclude<DisabledComponent>);
			for (auto entity : view)
			{
				auto [transform, camera] = view.get<TransformComponent, CameraComponent>(entity);
				if (camera.Primary)
				{
					mainCamera = &camera.Camera;
					cameraTransform = GetWorldTransform(Entity{ entity, this });
					mainCameraComp = &view.get<CameraComponent>(entity);
					break;
				}
			}
		}

		if (mainCamera)
		{
			// 3D first: EndScene flushes while the shared camera UBO still holds 3D data;
			// the 2D BeginScene below rewrites it for the 2D pass.
			Renderer3D::BeginScene(*mainCamera, cameraTransform);
			GatherAndDraw3DItems();
			Renderer3D::EndScene();

			Renderer2D::BeginScene(*mainCamera, cameraTransform);

			if (mainCameraComp)
				DrawCameraBackground(*mainCameraComp, cameraTransform);

						GatherAndDrawRenderItems();

			Renderer2D::EndScene();
		}

		// Screen-space game UI draws on top of the world pass.
		UIRenderer::RenderUI(this);

		if (isStepFrame && m_StepFrames == 0 && m_IsPaused)
		{
			AudioEngine::PauseAllSounds();
		}

		// Scene change - checked after render so the current frame still draws
		int pending = CSharpScriptEngine::GetPendingSceneChange();
		if (pending != -1)
			CSharpScriptEngine::ClearPendingSceneChange();
		return pending;
	}

	// Particles are world-space quads with life-driven color/size (t = 0 fresh -> 1 dead).
	void Scene::DrawParticles(entt::entity entity, const glm::mat4& worldTransform)
	{
		auto& ps = m_Registry.get<ParticleSystemComponent>(entity);
		glm::vec3 origin(worldTransform[3]);
		for (const auto& p : ps.Particles)
		{
			float t = p.Life / p.MaxLife;
			glm::vec4 color = glm::mix(ps.ColorStart, ps.ColorEnd, t);
			float size = glm::mix(ps.SizeStart, ps.SizeEnd, t);
			if (size <= 0.0f)
				continue;
			glm::mat4 transform = glm::translate(glm::mat4(1.0f),
				glm::vec3(origin.x + p.Position.x, origin.y + p.Position.y, origin.z))
				* glm::scale(glm::mat4(1.0f), glm::vec3(size, size, 1.0f));
			if (ps.Texture)
				Renderer2D::DrawQuad(transform, ps.Texture, glm::vec2(1.0f), color);
			else
				Renderer2D::DrawQuad(transform, color);
		}
	}

	void Scene::DrawTilemapTiles(Entity entity, const glm::mat4& worldTransform)
	{
		auto& tm = entity.GetComponent<TilemapComponent>();
		if (!tm.TilesetTexture || tm.Tiles.empty()) return;

		glm::vec2 origin(worldTransform[3].x, worldTransform[3].y);
		// Tile size = entity scale (per axis); Z from the transform so tilemaps layer against sprites.
		glm::vec2 T(glm::length(worldTransform[0]), glm::length(worldTransform[1]));
		if (T.x <= 0.0f || T.y <= 0.0f) return;
		const float z = worldTransform[3].z;
		const int id = (int)(uint32_t)(entt::entity)entity;

		for (auto& [cell, idx] : tm.Tiles)
		{
			Ref<SubTexture2D> sub = tm.GetTileSubTexture(idx);
			if (!sub) continue;
			glm::vec2 center((cell.first + 0.5f) * T.x, (cell.second + 0.5f) * T.y);
			glm::mat4 tileXf = glm::translate(glm::mat4(1.0f), glm::vec3(origin + center, z))
				* glm::scale(glm::mat4(1.0f), glm::vec3(T, 1.0f));
			Renderer2D::DrawQuad(tileXf, sub, glm::vec2(1.0f), tm.Tint, id);
		}
	}

	void Scene::SetPaused(bool paused)
	{
		if (m_IsPaused != paused)
		{
			m_IsPaused = paused;
			if (m_IsPaused)
			{
				AudioEngine::PauseAllSounds();
			}
			else
			{
				AudioEngine::ResumeAllSounds();
			}
		}
	}

	void Scene::Step(int frames)
	{
		m_StepFrames += frames;
	}

	void Scene::OnUpdateEditor(Timestep ts, EditorCamera& camera)
	{
		// 3D first (see the runtime pass for the shared camera UBO ordering note).
		Renderer3D::BeginScene(camera);
		GatherAndDraw3DItems();
		Renderer3D::EndScene();

		Renderer2D::BeginScene(camera);

		// Advance animators for ALL entities (not just visible ones) before the culled gather.
		{
			auto animatorView = m_Registry.view<AnimatorComponent>(entt::exclude<DisabledComponent>);
			for (auto e : animatorView)
				animatorView.get<AnimatorComponent>(e).Update(ts);
		}

		// Editor preview of particle systems.
		{
			auto psView = m_Registry.view<TransformComponent, ParticleSystemComponent>(entt::exclude<DisabledComponent>);
			for (auto e : psView)
				psView.get<ParticleSystemComponent>(e).Update(ts, glm::vec3(GetWorldTransform(Entity{ e, this })[3]));
		}

		Entity primaryCamEntity = GetPrimaryCameraEntity();
		if (primaryCamEntity && primaryCamEntity.HasComponent<CameraComponent>())
		{
			auto& camComp = primaryCamEntity.GetComponent<CameraComponent>();
			DrawCameraBackground(camComp, GetWorldTransform(primaryCamEntity));
		}

		GatherAndDrawRenderItems();

		Renderer2D::EndScene();

		// Editor preview of the screen-space game UI.
		UIRenderer::RenderUI(this);
	}

	// Camera background image stretched over the camera plane at z=-0.9 (behind all default content).
	void Scene::DrawCameraBackground(const CameraComponent& camComp, const glm::mat4& cameraTransform)
	{
		if (!camComp.BackgroundImage)
			return;

		float orthoSize = camComp.Camera.GetOrthographicSize();
		float aspectRatio = camComp.Camera.GetAspectRatio();
		glm::vec3 camPos = glm::vec3(cameraTransform[3]);
		glm::mat4 bgTransform = glm::translate(glm::mat4(1.0f), glm::vec3(camPos.x, camPos.y, -0.9f))
			* glm::scale(glm::mat4(1.0f), glm::vec3(orthoSize * aspectRatio * 2.0f, orthoSize * 2.0f, 1.0f));
		Renderer2D::DrawQuad(bgTransform, camComp.BackgroundImage, camComp.BackgroundTilingFactor);
	}

	// The 3D render pass: submits scene lights, then draws every visible mesh (depth-tested, unsorted).
	void Scene::GatherAndDraw3DItems()
	{
		// Lights: one directional (the first in the scene wins), then point and spot lights up to
		// the UBO capacity. Everything is resolved in world space so a light parented under a
		// moved or rotated entity follows it.
		SceneLightData lights;
		bool hasDirectional = false;
		auto lightView = m_Registry.view<TransformComponent, LightComponent>(entt::exclude<DisabledComponent>);
		for (auto e : lightView)
		{
			auto& light = lightView.get<LightComponent>(e);
			const glm::mat4 world = GetWorldTransform(Entity{ e, this });
			const glm::vec3 position(world[3]);
			const glm::vec3 forward = glm::mat3(world) * glm::vec3(0.0f, 0.0f, -1.0f);
			const float forwardLength = glm::length(forward);
			const glm::vec3 direction = (forwardLength > 0.0f) ? forward / forwardLength : glm::vec3(0.0f, -1.0f, 0.0f);
			const glm::vec3 color = Math::SRGBToLinear(light.Color);

			switch (light.Type)
			{
			case LightComponent::LightType::Directional:
				if (!hasDirectional)
				{
					hasDirectional = true;
					lights.Directional.DirectionAndIntensity = { direction.x, direction.y, direction.z, light.Intensity };
					lights.Directional.ColorAndEnabled = { color.r, color.g, color.b, 1.0f };
				}
				break;
			case LightComponent::LightType::Point:
				if (lights.LightCounts.x < (int)SceneLightData::MaxPointLights)
				{
					auto& point = lights.Points[lights.LightCounts.x++];
					point.PositionAndRange = { position.x, position.y, position.z, light.Range };
					point.ColorAndIntensity = { color.r, color.g, color.b, light.Intensity };
				}
				break;
			case LightComponent::LightType::Spot:
				if (lights.LightCounts.y < (int)SceneLightData::MaxSpotLights)
				{
					auto& spot = lights.Spots[lights.LightCounts.y++];
					spot.PositionAndRange = { position.x, position.y, position.z, light.Range };
					spot.DirectionAndOuterCos = { direction.x, direction.y, direction.z, glm::cos(glm::radians(light.OuterConeAngleDeg)) };
					spot.ColorAndInnerCos = {
						color.r * light.Intensity, color.g * light.Intensity, color.b * light.Intensity,
						glm::cos(glm::radians(light.InnerConeAngleDeg)) };
				}
				break;
			}
		}
		Renderer3D::SubmitLights(lights);

		// Meshes: lazy-load handles, then draw with the entity id for editor picking.
		auto meshView = m_Registry.view<TransformComponent, MeshRendererComponent>(entt::exclude<DisabledComponent>);
		for (auto e : meshView)
		{
			auto& meshComp = meshView.get<MeshRendererComponent>(e);
			if (meshComp.MeshPath.empty())
				continue;
			if (!meshComp.MeshHandle)
				meshComp.MeshHandle = Mesh::Create(meshComp.MeshPath);
			if (!meshComp.MeshHandle || !meshComp.MeshHandle->IsValid())
				continue;

			// Lazy-load the material maps (missing files degrade to the 1x1 white fallback, like the albedo texture).
			if (!meshComp.Texture && !meshComp.TexturePath.empty())
				meshComp.Texture = Texture2D::Create(meshComp.TexturePath, meshComp.FilterMode);
			if (!meshComp.NormalTexture && !meshComp.NormalTexturePath.empty())
				meshComp.NormalTexture = Texture2D::Create(meshComp.NormalTexturePath, meshComp.FilterMode);
			if (!meshComp.ORMTexture && !meshComp.ORMTexturePath.empty())
				meshComp.ORMTexture = Texture2D::Create(meshComp.ORMTexturePath, meshComp.FilterMode);
			if (!meshComp.EmissiveTexture && !meshComp.EmissiveTexturePath.empty())
				meshComp.EmissiveTexture = Texture2D::Create(meshComp.EmissiveTexturePath, meshComp.FilterMode);

			MeshDrawParams params;
			params.Color = meshComp.Color;
			params.TilingFactor = meshComp.TilingFactor;
			params.AlbedoTexture = meshComp.Texture;
			params.NormalTexture = meshComp.NormalTexture;
			params.ORMTexture = meshComp.ORMTexture;
			params.EmissiveTexture = meshComp.EmissiveTexture;
			params.Metallic = meshComp.Metallic;
			params.Roughness = meshComp.Roughness;
			params.AOFactor = meshComp.AOFactor;
			params.NormalScale = meshComp.NormalScale;
			params.EmissiveColor = meshComp.EmissiveColor;
			params.EmissiveStrength = meshComp.EmissiveStrength;

			glm::mat4 worldTransform = GetWorldTransform(Entity{ e, this });
			Renderer3D::DrawMesh(worldTransform, meshComp.MeshHandle, params, (int)(uint32_t)(entt::entity)e);
		}
	}

	// The one 2D render pass, shared by the runtime and the editor viewport: gather visible sprites,
	// circles and tilemaps, sort back-to-front (Layer -> Order -> Z -> UUID) and draw. The caller owns
	// the camera, BeginScene/EndScene and any animator pre-pass.
	void Scene::GatherAndDrawRenderItems()
	{
		static std::vector<RenderItem> renderItems; // reused scratch (main thread only)
		renderItems.clear();

		// Gather sprites - skip disabled or off-screen entities
		auto spriteGroup = m_Registry.group<TransformComponent>(entt::get<SpriteRendererComponent>, entt::exclude<DisabledComponent>);
		for (auto entity : spriteGroup)
		{
			auto [transform, sprite] = spriteGroup.get<TransformComponent, SpriteRendererComponent>(entity);
			glm::mat4 worldTransform = GetWorldTransform(Entity{ entity, this });

			glm::vec3 pos = glm::vec3(worldTransform[3]);
			glm::vec2 scale = glm::vec2(glm::length(worldTransform[0]), glm::length(worldTransform[1]));
			if (!Renderer2D::IsVisibleInFrustum(pos, scale))
			{
				Renderer2D::GetStats().CulledQuadCount++;
				continue;
			}

			renderItems.push_back({ RenderItem::ItemType::Sprite, entity, sprite.SortingLayer, sprite.SortingOrder, worldTransform[3].z, worldTransform });
			renderItems.back().UUID = (uint64_t)m_Registry.get<IDComponent>(entity).ID;
		}

		// Gather circles - skip disabled or off-screen entities
		auto circleView = m_Registry.view<TransformComponent, CircleRendererComponent>(entt::exclude<DisabledComponent>);
		for (auto entity : circleView)
		{
			auto [transform, circle] = circleView.get<TransformComponent, CircleRendererComponent>(entity);
			glm::mat4 worldTransform = GetWorldTransform(Entity{ entity, this });

			glm::vec3 pos = glm::vec3(worldTransform[3]);
			glm::vec2 scale = glm::vec2(glm::length(worldTransform[0]), glm::length(worldTransform[1]));
			if (!Renderer2D::IsVisibleInFrustum(pos, scale))
			{
				Renderer2D::GetStats().CulledQuadCount++;
				continue;
			}

			renderItems.push_back({ RenderItem::ItemType::Circle, entity, circle.SortingLayer, circle.SortingOrder, worldTransform[3].z, worldTransform });
			renderItems.back().UUID = (uint64_t)m_Registry.get<IDComponent>(entity).ID;
		}

		// Gather tilemaps - each renders all its tiles at its sort slot (mixes with sprites).
		{
			auto tmView = m_Registry.view<TilemapComponent>(entt::exclude<DisabledComponent>);
			for (auto e : tmView)
			{
				auto& tm = tmView.get<TilemapComponent>(e);
				glm::mat4 worldTransform = GetWorldTransform(Entity{ e, this });
				renderItems.push_back({ RenderItem::ItemType::Tilemap, e, tm.SortingLayer, tm.SortingOrder, worldTransform[3].z, worldTransform });
				renderItems.back().UUID = (uint64_t)m_Registry.get<IDComponent>(e).ID;
			}
		}

		// Gather particle systems - drawn at their own sort slot (world-space quads).
		{
			auto psView = m_Registry.view<ParticleSystemComponent>(entt::exclude<DisabledComponent>);
			for (auto e : psView)
			{
				auto& ps = psView.get<ParticleSystemComponent>(e);
				glm::mat4 worldTransform = GetWorldTransform(Entity{ e, this });
				renderItems.push_back({ RenderItem::ItemType::Particles, e, ps.SortingLayer, ps.SortingOrder, worldTransform[3].z, worldTransform });
				renderItems.back().UUID = (uint64_t)m_Registry.get<IDComponent>(e).ID;
			}
		}

		// Back-to-front sorting by Layer -> Order -> Z -> UUID
		std::stable_sort(renderItems.begin(), renderItems.end(), [](const RenderItem& a, const RenderItem& b) {
			if (a.SortingLayer != b.SortingLayer)
				return a.SortingLayer < b.SortingLayer;
			if (a.SortingOrder != b.SortingOrder)
				return a.SortingOrder < b.SortingOrder;
			if (a.Z != b.Z)
				return a.Z < b.Z;
			return a.UUID < b.UUID;
		});

		// Draw all sorted items; the caller's animator pre-pass keeps off-screen animations advancing.
		for (const auto& item : renderItems)
		{
			if (item.Type == RenderItem::ItemType::Sprite)
			{
				auto& sprite = m_Registry.get<SpriteRendererComponent>(item.EntityID);
				auto* animator = m_Registry.try_get<AnimatorComponent>(item.EntityID);
				if (animator)
				{
					Ref<SubTexture2D> subTexture = animator->GetCurrentSubTexture();
					if (subTexture)
					{
						glm::vec4 contentFrac = animator->GetCurrentFrameContentFrac();
						Renderer2D::DrawQuad(item.WorldTransform, subTexture, sprite.TilingFactor, sprite.Color, (int)item.EntityID, sprite.AspectMode,
							animator->GetCurrentFramePivot(), animator->GetMaxContentPixelSize(),
							(contentFrac.x >= 0.0f) ? &contentFrac : nullptr);
						continue;
					}
				}
				Renderer2D::DrawSprite(item.WorldTransform, sprite, (int)item.EntityID, ResolveCustomShader(sprite));
			}
			else if (item.Type == RenderItem::ItemType::Tilemap)
			{
				DrawTilemapTiles(Entity{ item.EntityID, this }, item.WorldTransform);
			}
			else if (item.Type == RenderItem::ItemType::Particles)
			{
				DrawParticles(item.EntityID, item.WorldTransform);
			}

			else if (item.Type == RenderItem::ItemType::Circle)
			{
				auto& circle = m_Registry.get<CircleRendererComponent>(item.EntityID);
				Renderer2D::DrawCircle(item.WorldTransform, circle.Color, circle.Thickness, circle.Fade, (int)item.EntityID);
			}
		}
	}

	void Scene::OnViewportResize(uint32_t width, uint32_t height)
	{
		// Zero viewports occur during editor layout/minimize - keep the last good size.
		if (width == 0 || height == 0)
			return;

		m_ViewportWidth = width;
		m_ViewportHeight = height;

		// Resize the cameras that haven't locked their viewport aspect ratio
		auto view = m_Registry.view<CameraComponent>();
		for (auto entity : view)
		{
			auto& cameraComponent = view.get<CameraComponent>(entity);
			if (!cameraComponent.FixedAspectRatio)
				cameraComponent.Camera.SetViewportSize(width, height);
		}
	}

	Entity Scene::DuplicateEntity(Entity entity)
	{
		// Attach the duplicate to the same parent as the original
		return DuplicateEntityRecursive(entity, GetParent(entity));
	}

	Entity Scene::DuplicateEntityRecursive(Entity entity, Entity parent)
	{
		std::string name = entity.GetName();
		Entity newEntity = CreateEntity(name);

		// Copy everything except RelationshipComponent - verbatim copy would corrupt the hierarchy.
#define X(COMP) CopyComponentIfExists<COMP>(newEntity, entity);
		WF_FOREACH_COMPONENT(X)
#undef X

		// Preserve Lua-disabled state in duplicates too (tag component via direct registry emplace).
		if (entity.HasComponent<DisabledComponent>())
			m_Registry.emplace_or_replace<DisabledComponent>((entt::entity)newEntity);

		// Copies must not share the original's Box2D body/fixture pointers - corrupts the simulation.
		if (newEntity.HasComponent<Rigidbody2DComponent>())
		{
			newEntity.GetComponent<Rigidbody2DComponent>().RuntimeBody = nullptr;
			CreateRuntimePhysicsBody(newEntity); // no-op when not running
		}
		if (newEntity.HasComponent<BoxCollider2DComponent>())
			newEntity.GetComponent<BoxCollider2DComponent>().RuntimeFixture = nullptr;
		if (newEntity.HasComponent<CircleCollider2DComponent>())
			newEntity.GetComponent<CircleCollider2DComponent>().RuntimeFixture = nullptr;
		if (newEntity.HasComponent<PolygonCollider2DComponent>())
			newEntity.GetComponent<PolygonCollider2DComponent>().RuntimeFixture = nullptr;

		// Link into the hierarchy directly - ParentEntity would treat the copied local transform as world.
		if (parent)
		{
			auto& childRel = newEntity.HasComponent<RelationshipComponent>()
				? newEntity.GetComponent<RelationshipComponent>()
				: newEntity.AddComponent<RelationshipComponent>();
			childRel.Parent = parent.GetUUID();

			auto& parentRel = parent.HasComponent<RelationshipComponent>()
				? parent.GetComponent<RelationshipComponent>()
				: parent.AddComponent<RelationshipComponent>();
			parentRel.Children.push_back(newEntity.GetUUID());
		}

		// Duplicate children recursively
		if (entity.HasComponent<RelationshipComponent>())
		{
			auto children = entity.GetComponent<RelationshipComponent>().Children; // copy - list mutates below
			for (auto childUUID : children)
			{
				Entity child = GetEntityByUUID(childUUID);
				if (child)
					DuplicateEntityRecursive(child, newEntity);
			}
		}

		return newEntity;
	}

	Entity Scene::GetPrimaryCameraEntity()
	{
		// Disabled cameras are excluded from rendering - they must not drive it either.
		auto view = m_Registry.view<CameraComponent>(entt::exclude<DisabledComponent>);
		for (auto entity : view)
		{
			const auto& camera = view.get<CameraComponent>(entity);
			if (camera.Primary)
				return Entity{ entity, this };
		}
		return {};
	}

	template<typename T>
	void Scene::OnComponentAdded(Entity entity, T& component)
	{
		static_assert(sizeof(T) != sizeof(T), "Unsupported component type in OnComponentAdded.");
	}

	template<>
	void Scene::OnComponentAdded<IDComponent>(Entity entity, IDComponent& component) {}

	template<>
	void Scene::OnComponentAdded<RelationshipComponent>(Entity entity, RelationshipComponent& component) {}

	template<>
	void Scene::OnComponentAdded<ScriptComponent>(Entity entity, ScriptComponent& component) {}

	template<>
	void Scene::OnComponentAdded<LifetimeComponent>(Entity entity, LifetimeComponent& component) {}

	template<>
	void Scene::OnComponentAdded<TransformComponent>(Entity entity, TransformComponent& component) {}

	template<>
	void Scene::OnComponentAdded<SpriteRendererComponent>(Entity entity, SpriteRendererComponent& component) {}

	template<>
	void Scene::OnComponentAdded<AnimatorComponent>(Entity entity, AnimatorComponent& component) {}

	template<>
	void Scene::OnComponentAdded<ParticleSystemComponent>(Entity entity, ParticleSystemComponent& component) {}

	template<>
	void Scene::OnComponentAdded<CircleRendererComponent>(Entity entity, CircleRendererComponent& component) {}

	template<>
	void Scene::OnComponentAdded<CameraComponent>(Entity entity, CameraComponent& component)
	{
		if (m_ViewportWidth > 0 && m_ViewportHeight > 0)
			component.Camera.SetViewportSize(m_ViewportWidth, m_ViewportHeight);
	}

	template<>
	void Scene::OnComponentAdded<TagComponent>(Entity entity, TagComponent& component) {}


	template<>
	void Scene::OnComponentAdded<Rigidbody2DComponent>(Entity entity, Rigidbody2DComponent& component) {}

	template<>
	void Scene::OnComponentAdded<BoxCollider2DComponent>(Entity entity, BoxCollider2DComponent& component) {}

	template<>
	void Scene::OnComponentAdded<CircleCollider2DComponent>(Entity entity, CircleCollider2DComponent& component) {}

	template<>
	void Scene::OnComponentAdded<PolygonCollider2DComponent>(Entity entity, PolygonCollider2DComponent& component) {}

	template<>
	void Scene::OnComponentAdded<MeshRendererComponent>(Entity entity, MeshRendererComponent& component) {}

	template<>
	void Scene::OnComponentAdded<LightComponent>(Entity entity, LightComponent& component) {}

	template<>
	void Scene::OnComponentAdded<Rigidbody3DComponent>(Entity entity, Rigidbody3DComponent& component) {}

	template<>
	void Scene::OnComponentAdded<BoxCollider3DComponent>(Entity entity, BoxCollider3DComponent& component) {}

	template<>
	void Scene::OnComponentAdded<SphereCollider3DComponent>(Entity entity, SphereCollider3DComponent& component) {}

	template<>
	void Scene::OnComponentAdded<CapsuleCollider3DComponent>(Entity entity, CapsuleCollider3DComponent& component) {}

	template<>
	void Scene::OnComponentAdded<UICanvasComponent>(Entity entity, UICanvasComponent& component) {}

	template<>
	void Scene::OnComponentAdded<RectTransformComponent>(Entity entity, RectTransformComponent& component) {}

	template<>
	void Scene::OnComponentAdded<UIImageComponent>(Entity entity, UIImageComponent& component) {}

	template<>
	void Scene::OnComponentAdded<UITextComponent>(Entity entity, UITextComponent& component) {}

	template<>
	void Scene::OnComponentAdded<UIButtonComponent>(Entity entity, UIButtonComponent& component) {}

	template<>
	void Scene::OnComponentAdded<UIProgressBarComponent>(Entity entity, UIProgressBarComponent& component) {}

	template<>
	void Scene::OnComponentAdded<TilemapComponent>(Entity entity, TilemapComponent& component)
	{
		component.TileCache.clear();
	}

	template<>
	void Scene::OnComponentAdded<TilemapColliderComponent>(Entity entity, TilemapColliderComponent& component) {}
}