#pragma once

#include "Camera.h"
#include "Waffle/Core/Timestep.h"
#include "Waffle/Events/KeyEvent.h"
#include "Waffle/Events/MouseEvent.h"

#include <glm/glm.hpp>

namespace Waffle {

	class EditorCamera : public Camera
	{
	private:
		float m_FOV = 45.0f, m_AspectRatio = 1.778f, m_NearClip = 0.1f, m_FarClip = 1000.0f;

		// MSAA samples for the viewport render target while the editor camera is driving it (1 = off, 2/4/8).
		uint32_t m_SampleCount = 4;

		glm::mat4 m_ViewMatrix;
		glm::vec3 m_Position = { 0.0f, 0.0f, -10.0f };
		glm::vec3 m_FocalPoint = { 0.0f, 0.0f, 0.0f };

		glm::vec2 m_InitialMousePosition;

		float m_Distance = 10.0f;
		float m_Pitch = 0.0f, m_Yaw = 0.0f;

		float m_ViewportWidth = 1280, m_ViewportHeight = 720;
	public:
		EditorCamera() = default;
		EditorCamera(float fov, float aspectRatio, float nearClip, float farClip);

		void OnUpdate(Timestep ts, bool allowInput = true);
		void OnEvent(Event& e);

		inline float GetDistance() const { return m_Distance; }
		inline void SetDistance(float distance) { m_Distance = distance; }

		// Orbit angles in radians: positive pitch looks down, positive yaw swings the camera
		// round towards -X while it keeps looking at the focal point.
		inline void SetOrbit(float pitch, float yaw) { m_Pitch = pitch; m_Yaw = yaw; UpdateView(); }

		inline const glm::vec3& GetFocalPoint() const { return m_FocalPoint; }
		inline void SetFocalPoint(const glm::vec3& focalPoint) { m_FocalPoint = focalPoint; }

		inline void SetViewportSize(float width, float height)
		{
			// A zero viewport (collapsed panel, startup layout, minimized window) would divide by zero in glm::perspective.
			if (width <= 0.0f || height <= 0.0f)
				return;
			m_ViewportWidth = width;
			m_ViewportHeight = height;
			UpdateProjection();
		}

		const glm::mat4& GetViewMatrix() const { return m_ViewMatrix; }
		glm::mat4 GetViewProjection() const { return m_Projection * m_ViewMatrix; }

		glm::vec3 GetUpDirection() const;
		glm::vec3 GetRightDirection() const;
		glm::vec3 GetForwardDirection() const;
		const glm::vec3& GetPosition() const { return m_Position; }
		glm::quat GetOrientation() const;

		float GetPitch() const { return m_Pitch; }
		float GetYaw() const { return m_Yaw; }

		// Viewport MSAA while the editor camera is the active view (edit mode).
		uint32_t GetSampleCount() const { return m_SampleCount; }
		void SetSampleCount(uint32_t samples) { m_SampleCount = samples; }
	private:
		void UpdateProjection();
		void UpdateView();

		bool OnMouseScroll(MouseScrolledEvent& e);

		void MousePan(const glm::vec2& delta);
		void MouseRotate(const glm::vec2& delta);
		void MouseZoom(float delta);

		glm::vec3 CalculatePosition() const;

		std::pair<float, float> PanSpeed() const;
		float RotationSpeed() const;
		float ZoomSpeed() const;
	};
}
