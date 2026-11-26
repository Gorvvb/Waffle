#pragma once

#include <glm/glm.hpp>

#include <cmath>

namespace Waffle {
	namespace Math {

		// Extracts Translation, Euler Rotation (radians), and Scale from a 4x4 Transformation Matrix
		bool DecomposeTransform(const glm::mat4& transform, glm::vec3& translation, glm::vec3& rotation, glm::vec3& scale);

		// Color pickers and image files are sRGB; lighting is evaluated in linear space.
		inline float SRGBToLinear(float srgb)
		{
			return (srgb <= 0.04045f) ? srgb / 12.92f : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
		}

		inline glm::vec3 SRGBToLinear(const glm::vec3& srgb)
		{
			return { SRGBToLinear(srgb.r), SRGBToLinear(srgb.g), SRGBToLinear(srgb.b) };
		}
	}
}