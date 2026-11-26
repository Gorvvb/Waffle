//--------------------------
// - Waffle 3D -
// - Renderer3D Mesh Shader
//--------------------------
// Lighting runs in linear color space and is tone mapped at the end of the fragment shader:
// sRGB albedo in -> hemisphere ambient + directional / point / spot direct lighting (Lambert
// diffuse, energy-normalized Blinn-Phong specular) -> ACES filmic tone mapping -> sRGB out.
// The Lights block mirrors SceneLightData (Renderer3D.h) - keep the two in sync.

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
	vec4 DirectionAndIntensity; // xyz = unit direction the light travels, w = intensity
	vec4 ColorAndEnabled;       // rgb = linear color, a = enabled
};

struct PointLightData
{
	vec4 PositionAndRange;      // xyz = world position, w = range
	vec4 ColorAndIntensity;     // rgb = linear color, a = intensity
};

struct SpotLightData
{
	vec4 PositionAndRange;      // xyz = world position, w = range
	vec4 DirectionAndOuterCos;  // xyz = unit direction the cone points, w = cos(outer cone angle)
	vec4 ColorAndInnerCos;      // rgb = linear color x intensity, a = cos(inner cone angle)
};

// std140: every member is 16 bytes wide, so the layout does not depend on GLM's alignment.
layout(std140, binding = 1) uniform Lights
{
	DirectionalLightData u_Directional;
	vec4 u_CameraPosition;
	ivec4 u_LightCounts;                          // x = point lights, y = spot lights
	PointLightData u_PointLights[WF_MAX_POINT_LIGHTS];
	SpotLightData u_SpotLights[WF_MAX_SPOT_LIGHTS];
};

const float PI = 3.14159265359;

// Ambient fill from the hemisphere: sky above, ground below. Subtle by design - it keeps
// unlit faces readable without flattening the contrast of the direct lights.
const vec3 AmbientSky = vec3(0.21, 0.23, 0.28);
const vec3 AmbientGround = vec3(0.04, 0.04, 0.05);

// Specular reflectance of common dielectrics (plastic, paint, wood, stone) at normal incidence.
const float DielectricF0 = 0.04;

float saturate(float x) { return clamp(x, 0.0, 1.0); }
vec3 saturate(vec3 x) { return clamp(x, vec3(0.0), vec3(1.0)); }

vec3 sRGBToLinear(vec3 c)
{
	return mix(pow((c + 0.055) / 1.055, vec3(2.4)), c / 12.92, lessThanEqual(c, vec3(0.04045)));
}

vec3 linearToSRGB(vec3 c)
{
	return mix(pow(c, vec3(1.0 / 2.4)) * 1.055 - 0.055, c * 12.92, lessThanEqual(c, vec3(0.0031308)));
}

// ACES filmic tone mapping (Stephen Hill's fit of the ACES RRT + ODT). Highlights roll off
// smoothly instead of clipping, so overlapping lights keep their falloff and color.
vec3 toneMapACES(vec3 color)
{
	const mat3 inputMatrix = mat3(
		0.59719, 0.07600, 0.02840,
		0.35458, 0.90834, 0.13383,
		0.04823, 0.01566, 0.83777);
	const mat3 outputMatrix = mat3(
		 1.60475, -0.10208, -0.00327,
		-0.53108,  1.10813, -0.07276,
		-0.07367, -0.00605,  1.07602);

	color = inputMatrix * color / 0.6;
	vec3 a = color * (color + 0.0245786) - 0.000090537;
	vec3 b = color * (0.983729 * color + 0.4329510) + 0.238081;
	return saturate(outputMatrix * (a / b));
}

// Inverse-square falloff, windowed to reach zero exactly at the light's range.
float distanceAttenuation(float distanceSqr, float rangeSqr)
{
	float falloff = 1.0 / max(distanceSqr, 0.01); // clamped 10 cm from the light so the highlight cannot explode
	float normalized = distanceSqr / max(rangeSqr, 0.0001);
	float window = saturate(1.0 - normalized * normalized); // 1 - (distance / range)^4
	return falloff * window * window;
}

// Lambert diffuse plus energy-normalized Blinn-Phong specular with Schlick's Fresnel term.
// Higher shininess concentrates (and brightens) the highlight instead of just shrinking it.
vec3 directLighting(vec3 albedo, float shininess, vec3 N, vec3 V, vec3 L, vec3 radiance)
{
	float NdotL = saturate(dot(N, L));
	if (NdotL <= 0.0)
		return vec3(0.0); // the light is behind the surface

	vec3 halfVector = V + L;
	vec3 H = dot(halfVector, halfVector) > 1e-8 ? normalize(halfVector) : N;
	float NdotH = saturate(dot(N, H));
	float HdotV = saturate(dot(H, V));
	float normalization = (shininess + 8.0) / (8.0 * PI);
	float fresnel = DielectricF0 + (1.0 - DielectricF0) * pow(1.0 - HdotV, 5.0);
	vec3 specular = vec3(normalization * pow(NdotH, shininess) * fresnel);
	return (albedo + specular) * (radiance * NdotL);
}

// Sampler array indices stay compile-time constants: dynamic indexing of sampler arrays is
// not portable. Slot 0 is the white texture.
vec3 SampleAlbedo(vec2 uv)
{
	switch(int(v_TexIndex))
	{
#if WF_MAX_TEXTURE_SLOTS > 0
		case  0: return sRGBToLinear(texture(u_Textures[ 0], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 1
		case  1: return sRGBToLinear(texture(u_Textures[ 1], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 2
		case  2: return sRGBToLinear(texture(u_Textures[ 2], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 3
		case  3: return sRGBToLinear(texture(u_Textures[ 3], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 4
		case  4: return sRGBToLinear(texture(u_Textures[ 4], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 5
		case  5: return sRGBToLinear(texture(u_Textures[ 5], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 6
		case  6: return sRGBToLinear(texture(u_Textures[ 6], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 7
		case  7: return sRGBToLinear(texture(u_Textures[ 7], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 8
		case  8: return sRGBToLinear(texture(u_Textures[ 8], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 9
		case  9: return sRGBToLinear(texture(u_Textures[ 9], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 10
		case 10: return sRGBToLinear(texture(u_Textures[10], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 11
		case 11: return sRGBToLinear(texture(u_Textures[11], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 12
		case 12: return sRGBToLinear(texture(u_Textures[12], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 13
		case 13: return sRGBToLinear(texture(u_Textures[13], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 14
		case 14: return sRGBToLinear(texture(u_Textures[14], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 15
		case 15: return sRGBToLinear(texture(u_Textures[15], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 16
		case 16: return sRGBToLinear(texture(u_Textures[16], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 17
		case 17: return sRGBToLinear(texture(u_Textures[17], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 18
		case 18: return sRGBToLinear(texture(u_Textures[18], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 19
		case 19: return sRGBToLinear(texture(u_Textures[19], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 20
		case 20: return sRGBToLinear(texture(u_Textures[20], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 21
		case 21: return sRGBToLinear(texture(u_Textures[21], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 22
		case 22: return sRGBToLinear(texture(u_Textures[22], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 23
		case 23: return sRGBToLinear(texture(u_Textures[23], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 24
		case 24: return sRGBToLinear(texture(u_Textures[24], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 25
		case 25: return sRGBToLinear(texture(u_Textures[25], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 26
		case 26: return sRGBToLinear(texture(u_Textures[26], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 27
		case 27: return sRGBToLinear(texture(u_Textures[27], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 28
		case 28: return sRGBToLinear(texture(u_Textures[28], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 29
		case 29: return sRGBToLinear(texture(u_Textures[29], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 30
		case 30: return sRGBToLinear(texture(u_Textures[30], uv).rgb);
#endif
#if WF_MAX_TEXTURE_SLOTS > 31
		case 31: return sRGBToLinear(texture(u_Textures[31], uv).rgb);
#endif
	}
	return vec3(1.0);
}

void main()
{
	if (v_Color.a == 0.0)
		discard;

	float shininess = max(v_Shininess, 1.0);
	vec3 albedo = sRGBToLinear(v_Color.rgb) * SampleAlbedo(v_TexCoord * v_TilingFactor);

	vec3 N = normalize(v_Normal);
	vec3 V = u_CameraPosition.xyz - v_WorldPosition;
	V /= max(length(V), 1e-5);
	if (dot(N, V) < 0.0)
		N = -N; // surfaces are double-sided: light the face the viewer actually sees

	// Ambient fill from the hemisphere.
	vec3 color = albedo * mix(AmbientGround, AmbientSky, N.y * 0.5 + 0.5);

	// Directional: parallel rays, so only the entity's rotation matters.
	if (u_Directional.ColorAndEnabled.a > 0.0)
	{
		vec3 L = normalize(-u_Directional.DirectionAndIntensity.xyz);
		vec3 radiance = u_Directional.ColorAndEnabled.rgb * u_Directional.DirectionAndIntensity.w;
		color += directLighting(albedo, shininess, N, V, L, radiance);
	}

	// Point: omni-directional, falls off with the inverse square of the distance.
	for (int i = 0; i < u_LightCounts.x; i++)
	{
		vec3 toLight = u_PointLights[i].PositionAndRange.xyz - v_WorldPosition;
		float distanceSqr = dot(toLight, toLight);
		float range = u_PointLights[i].PositionAndRange.w;
		vec3 L = toLight * inversesqrt(max(distanceSqr, 1e-6));
		vec3 radiance = u_PointLights[i].ColorAndIntensity.rgb
			* (u_PointLights[i].ColorAndIntensity.w * distanceAttenuation(distanceSqr, range * range));
		color += directLighting(albedo, shininess, N, V, L, radiance);
	}

	// Spot: a point light narrowed to a cone with a soft edge (inner -> outer angle).
	for (int i = 0; i < u_LightCounts.y; i++)
	{
		vec3 toLight = u_SpotLights[i].PositionAndRange.xyz - v_WorldPosition;
		float distanceSqr = dot(toLight, toLight);
		float range = u_SpotLights[i].PositionAndRange.w;
		vec3 L = toLight * inversesqrt(max(distanceSqr, 1e-6));

		float cosOuter = u_SpotLights[i].DirectionAndOuterCos.w;
		float cosInner = max(u_SpotLights[i].ColorAndInnerCos.w, cosOuter + 0.0001);
		float cone = smoothstep(cosOuter, cosInner, dot(-L, u_SpotLights[i].DirectionAndOuterCos.xyz));
		vec3 radiance = u_SpotLights[i].ColorAndInnerCos.rgb * (distanceAttenuation(distanceSqr, range * range) * cone);
		color += directLighting(albedo, shininess, N, V, L, radiance);
	}

	// Display transform. The camera's optional post chain works on display values, so the
	// 3D shader owns the tone mapping.
	o_Color = vec4(linearToSRGB(toneMapACES(color)), v_Color.a);
	o_EntityID = v_EntityID;
}
