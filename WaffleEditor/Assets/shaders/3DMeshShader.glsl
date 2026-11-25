//--------------------------
// - Waffle 3D -
// - Renderer3D Mesh Shader
//--------------------------
// Lighting model: Blinn-Phong with one directional, WF_MAX_POINT_LIGHTS point and
// WF_MAX_SPOT_LIGHTS spot lights. The Lights UBO mirrors SceneLightData (Renderer3D.h) -
// keep the two in sync.

#type vertex
#version 460 core

layout (location = 0) in vec3 a_Position;
layout (location = 1) in vec3 a_Normal;
layout (location = 2) in vec2 a_TexCoord;
layout (location = 3) in vec4 a_Color;
layout (location = 4) in vec2 a_TilingFactor;
layout (location = 5) in float a_Shininess;
layout (location = 6) in float a_TexIndex;
layout (location = 7) in int a_EntityID;

layout(std140, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

layout (location = 0) out vec3 v_WorldPosition;
layout (location = 1) out vec3 v_Normal;
layout (location = 2) out vec2 v_TexCoord;
layout (location = 3) out vec4 v_Color;
layout (location = 4) out vec2 v_TilingFactor;
layout (location = 5) out flat float v_Shininess;
layout (location = 6) out flat float v_TexIndex;
layout (location = 7) out flat int v_EntityID;

void main()
{
	v_WorldPosition = a_Position;
	v_Normal = a_Normal;
	v_TexCoord = a_TexCoord;
	v_Color = a_Color;
	v_TilingFactor = a_TilingFactor;
	v_Shininess = a_Shininess;
	v_TexIndex = a_TexIndex;
	v_EntityID = a_EntityID;

	gl_Position = u_ViewProjection * vec4(a_Position, 1.0);
}

#type fragment
#version 460 core

layout(location = 0) out vec4 o_Color;
layout(location = 1) out int o_EntityID;

layout (location = 0) in vec3 v_WorldPosition;
layout (location = 1) in vec3 v_Normal;
layout (location = 2) in vec2 v_TexCoord;
layout (location = 3) in vec4 v_Color;
layout (location = 4) in vec2 v_TilingFactor;
layout (location = 5) in flat float v_Shininess;
layout (location = 6) in flat float v_TexIndex;
layout (location = 7) in flat int v_EntityID;

// WF_MAX_TEXTURE_SLOTS matches Renderer2DData::MaxTextureSlotCapacity (see 2DQuadShader.glsl).
#ifndef WF_MAX_TEXTURE_SLOTS
#define WF_MAX_TEXTURE_SLOTS 32
#endif

// Keep in sync with SceneLightData (Renderer3D.h).
#ifndef WF_MAX_POINT_LIGHTS
#define WF_MAX_POINT_LIGHTS 16
#endif
#ifndef WF_MAX_SPOT_LIGHTS
#define WF_MAX_SPOT_LIGHTS 8
#endif

layout (set = 1, binding = 0) uniform sampler2D u_Textures[WF_MAX_TEXTURE_SLOTS];

struct DirectionalLightData
{
	vec4 DirectionAndIntensity; // xyz = travel direction, w = intensity
	vec4 ColorAndEnabled;       // rgb = color, a = enabled
};

struct PointLightData
{
	vec4 PositionAndRadius;  // xyz = world position, w = radius
	vec4 ColorAndIntensity;  // rgb = color, a = intensity
};

struct SpotLightData
{
	vec4 PositionAndRange;        // xyz = world position, w = range
	vec4 DirectionAndOuterCos;    // xyz = travel direction, w = cos(outer cone)
	vec4 ColorInnerCosIntensity;  // rgb = color premultiplied by intensity, a = cos(inner cone)
};

layout(std140, binding = 1) uniform Lights
{
	DirectionalLightData u_Directional;
	int u_PointCount;
	int u_SpotCount;
	PointLightData u_PointLights[WF_MAX_POINT_LIGHTS];
	SpotLightData u_SpotLights[WF_MAX_SPOT_LIGHTS];
};

const float AmbientStrength = 0.12;
const float SpecularStrength = 0.5;

// Smooth windowed falloff (no singularity at the light position), 1 at the light -> 0 at radius.
float WindowedAttenuation(float distance, float radius)
{
	float t = clamp(1.0 - (distance / max(radius, 0.0001)), 0.0, 1.0);
	return t * t;
}

vec3 SampleTexture(vec2 uv)
{
	switch(int(v_TexIndex))
	{
#if WF_MAX_TEXTURE_SLOTS > 0
		case  0: return texture(u_Textures[ 0], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 1
		case  1: return texture(u_Textures[ 1], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 2
		case  2: return texture(u_Textures[ 2], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 3
		case  3: return texture(u_Textures[ 3], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 4
		case  4: return texture(u_Textures[ 4], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 5
		case  5: return texture(u_Textures[ 5], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 6
		case  6: return texture(u_Textures[ 6], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 7
		case  7: return texture(u_Textures[ 7], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 8
		case  8: return texture(u_Textures[ 8], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 9
		case  9: return texture(u_Textures[ 9], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 10
		case 10: return texture(u_Textures[10], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 11
		case 11: return texture(u_Textures[11], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 12
		case 12: return texture(u_Textures[12], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 13
		case 13: return texture(u_Textures[13], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 14
		case 14: return texture(u_Textures[14], uv).rgb;
#endif
#if WF_MAX_TEXTURE_SLOTS > 15
		case 15: return texture(u_Textures[15], uv).rgb;
#endif
	}
	return vec3(1.0);
}

void main()
{
	vec3 albedo = v_Color.rgb * SampleTexture(v_TexCoord * v_TilingFactor);
	if (v_Color.a == 0.0)
		discard;

	vec3 N = normalize(v_Normal);
	vec3 V = vec3(0.0, 0.0, 1.0); // camera-space approximation; Blinn-Phong specular is forgiving here
	vec3 lighting = albedo * AmbientStrength;

	// Directional
	if (u_Directional.ColorAndEnabled.a > 0.0)
	{
		vec3 L = normalize(-u_Directional.DirectionAndIntensity.xyz);
		float NdotL = max(dot(N, L), 0.0);
		lighting += NdotL * u_Directional.ColorAndEnabled.rgb * u_Directional.DirectionAndIntensity.w;

		vec3 H = normalize(L + V);
		lighting += pow(max(dot(N, H), 0.0), v_Shininess) * SpecularStrength
			* u_Directional.ColorAndEnabled.rgb * u_Directional.DirectionAndIntensity.w;
	}

	// Point
	for (int i = 0; i < u_PointCount; i++)
	{
		vec3 toLight = u_PointLights[i].PositionAndRadius.xyz - v_WorldPosition;
		float distance = length(toLight);
		vec3 L = toLight / max(distance, 0.0001);
		float attenuation = WindowedAttenuation(distance, u_PointLights[i].PositionAndRadius.w)
			* u_PointLights[i].ColorAndIntensity.a;
		vec3 radiance = u_PointLights[i].ColorAndIntensity.rgb * attenuation;

		float NdotL = max(dot(N, L), 0.0);
		lighting += NdotL * radiance;

		vec3 H = normalize(L + V);
		lighting += pow(max(dot(N, H), 0.0), v_Shininess) * SpecularStrength * radiance;
	}

	// Spot (point attenuation + soft cone)
	for (int i = 0; i < u_SpotCount; i++)
	{
		vec3 toLight = u_SpotLights[i].PositionAndRange.xyz - v_WorldPosition;
		float distance = length(toLight);
		vec3 L = toLight / max(distance, 0.0001);
		float attenuation = WindowedAttenuation(distance, u_SpotLights[i].PositionAndRange.w);

		float cone = dot(normalize(v_WorldPosition - u_SpotLights[i].PositionAndRange.xyz),
			u_SpotLights[i].DirectionAndOuterCos.xyz);
		float coneFalloff = smoothstep(u_SpotLights[i].DirectionAndOuterCos.w,
			u_SpotLights[i].ColorInnerCosIntensity.a, cone);
		vec3 radiance = u_SpotLights[i].ColorInnerCosIntensity.rgb * attenuation * coneFalloff;

		float NdotL = max(dot(N, L), 0.0);
		lighting += NdotL * radiance;

		vec3 H = normalize(L + V);
		lighting += pow(max(dot(N, H), 0.0), v_Shininess) * SpecularStrength * radiance;
	}

	o_Color = vec4(lighting, v_Color.a);
	o_EntityID = v_EntityID;
}
