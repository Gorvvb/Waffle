//--------------------------
// - Waffle 3D -
// - Renderer3D Mesh Shader (PBR)
//--------------------------
// Metallic/roughness PBR. Lighting runs in linear color space and is tone mapped at the end of
// the fragment shader: sRGB albedo in -> Cook-Torrance BRDF (GGX distribution, Smith-Schlick
// geometry, Fresnel-Schlick) over hemisphere ambient + directional / point / spot lights ->
// emissive -> ACES filmic tone mapping -> sRGB out.
// Material data rides the batch vertex: up to 4 texture maps per draw (albedo / tangent-space
// normal / packed ORM / emissive) selected from the shared sampler pool by flat slot indices
// (0 = not assigned), plus scalar metallic / roughness / AO / normal-scale and an sRGB emissive
// color premultiplied by strength. An ORM texture (glTF convention: R = occlusion, G = roughness,
// B = metallic) multiplies the scalar factors.
// The Lights block mirrors SceneLightData (Renderer3D.h) - keep the two in sync.

#type vertex
#version 460 core

layout (location = 0) in vec3 a_Position;
layout (location = 1) in vec3 a_Normal;
layout (location = 2) in vec4 a_Tangent;
layout (location = 3) in vec2 a_TexCoord;
layout (location = 4) in vec4 a_Color;
layout (location = 5) in vec2 a_TilingFactor;
layout (location = 6) in vec4 a_TexIndices;
layout (location = 7) in vec4 a_PBRParams;
layout (location = 8) in vec3 a_EmissiveColor;
layout (location = 9) in int a_EntityID;

layout(std140, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

layout (location = 0) out vec3 v_WorldPosition;
layout (location = 1) out vec3 v_Normal;
layout (location = 2) out vec3 v_Tangent;
layout (location = 3) out flat float v_TangentHandedness;
layout (location = 4) out vec2 v_TexCoord;
layout (location = 5) out vec4 v_Color;
layout (location = 6) out vec2 v_TilingFactor;
layout (location = 7) out flat vec4 v_TexIndices;
layout (location = 8) out flat vec4 v_PBRParams;
layout (location = 9) out flat vec3 v_EmissiveColor;
layout (location = 10) out flat int v_EntityID;

void main()
{
	v_WorldPosition = a_Position;
	v_Normal = a_Normal;
	v_Tangent = a_Tangent.xyz;
	v_TangentHandedness = a_Tangent.w;
	v_TexCoord = a_TexCoord;
	v_Color = a_Color;
	v_TilingFactor = a_TilingFactor;
	v_TexIndices = a_TexIndices;
	v_PBRParams = a_PBRParams;
	v_EmissiveColor = a_EmissiveColor;
	v_EntityID = a_EntityID;

	gl_Position = u_ViewProjection * vec4(a_Position, 1.0);
}

#type fragment
#version 460 core

layout(location = 0) out vec4 o_Color;
layout(location = 1) out int o_EntityID;

layout (location = 0) in vec3 v_WorldPosition;
layout (location = 1) in vec3 v_Normal;
layout (location = 2) in vec3 v_Tangent;
layout (location = 3) in flat float v_TangentHandedness;
layout (location = 4) in vec2 v_TexCoord;
layout (location = 5) in vec4 v_Color;
layout (location = 6) in vec2 v_TilingFactor;
layout (location = 7) in flat vec4 v_TexIndices;
layout (location = 8) in flat vec4 v_PBRParams;
layout (location = 9) in flat vec3 v_EmissiveColor;
layout (location = 10) in flat int v_EntityID;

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

// glTF clamps alpha roughness to ~0.045 so the specular highlight never becomes a spike.
const float MinRoughness = 0.045;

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

// Sampler array indices stay compile-time constants: dynamic indexing of sampler arrays is
// not portable. Slot 0 is the white texture. One raw-vec4 switch serves every map kind - the
// per-map conversion (sRGB vs data) happens at the call sites.
vec4 SampleTexture(int slot, vec2 uv)
{
	switch (slot)
	{
#if WF_MAX_TEXTURE_SLOTS > 0
		case  0: return texture(u_Textures[ 0], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 1
		case  1: return texture(u_Textures[ 1], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 2
		case  2: return texture(u_Textures[ 2], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 3
		case  3: return texture(u_Textures[ 3], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 4
		case  4: return texture(u_Textures[ 4], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 5
		case  5: return texture(u_Textures[ 5], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 6
		case  6: return texture(u_Textures[ 6], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 7
		case  7: return texture(u_Textures[ 7], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 8
		case  8: return texture(u_Textures[ 8], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 9
		case  9: return texture(u_Textures[ 9], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 10
		case 10: return texture(u_Textures[10], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 11
		case 11: return texture(u_Textures[11], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 12
		case 12: return texture(u_Textures[12], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 13
		case 13: return texture(u_Textures[13], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 14
		case 14: return texture(u_Textures[14], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 15
		case 15: return texture(u_Textures[15], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 16
		case 16: return texture(u_Textures[16], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 17
		case 17: return texture(u_Textures[17], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 18
		case 18: return texture(u_Textures[18], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 19
		case 19: return texture(u_Textures[19], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 20
		case 20: return texture(u_Textures[20], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 21
		case 21: return texture(u_Textures[21], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 22
		case 22: return texture(u_Textures[22], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 23
		case 23: return texture(u_Textures[23], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 24
		case 24: return texture(u_Textures[24], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 25
		case 25: return texture(u_Textures[25], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 26
		case 26: return texture(u_Textures[26], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 27
		case 27: return texture(u_Textures[27], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 28
		case 28: return texture(u_Textures[28], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 29
		case 29: return texture(u_Textures[29], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 30
		case 30: return texture(u_Textures[30], uv);
#endif
#if WF_MAX_TEXTURE_SLOTS > 31
		case 31: return texture(u_Textures[31], uv);
#endif
	}
	return vec4(1.0);
}

// Cook-Torrance BRDF pieces (Karis/Epic formulation).
float DistributionGGX(float NdotH, float roughness)
{
	float a  = roughness * roughness;
	float a2 = a * a;
	float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
	return a2 / (PI * d * d + 1e-7);
}

// Smith visibility with Schlick-GGX; k is the direct-lighting variant ((roughness + 1)^2 / 8).
float GeometrySmith(float NdotV, float NdotL, float roughness)
{
	float k = (roughness + 1.0);
	k = (k * k) / 8.0;
	float gv = NdotV / (NdotV * (1.0 - k) + k);
	float gl = NdotL / (NdotL * (1.0 - k) + k);
	return gv * gl;
}

vec3 FresnelSchlick(float cosTheta, vec3 F0)
{
	return F0 + (1.0 - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}

// One direct light's contribution: Lambert diffuse + GGX specular, both energy aware.
vec3 DirectLighting(vec3 albedo, float metallic, float roughness, vec3 N, vec3 V, vec3 L, vec3 radiance)
{
	float NdotL = saturate(dot(N, L));
	if (NdotL <= 0.0)
		return vec3(0.0); // the light is behind the surface

	vec3 halfVector = V + L;
	vec3 H = dot(halfVector, halfVector) > 1e-8 ? normalize(halfVector) : N;
	float NdotV = saturate(dot(N, V));
	float NdotH = saturate(dot(N, H));
	float HdotV = saturate(dot(H, V));

	vec3 F0 = mix(vec3(DielectricF0), albedo, metallic);
	vec3 F = FresnelSchlick(HdotV, F0);
	float D = DistributionGGX(NdotH, roughness);
	float G = GeometrySmith(max(NdotV, 1e-4), NdotL, roughness);

	vec3 specular = (D * G * F) / (4.0 * max(NdotV, 1e-4) * NdotL + 1e-4);
	vec3 diffuse = (vec3(1.0) - F) * (1.0 - metallic) * albedo / PI;
	return (diffuse + specular) * (radiance * NdotL);
}

// World-space shading normal with tangent-space normal mapping. Slot 0 = no map assigned:
// fall back to the geometric normal. The frame orthonormalizes the interpolated tangent against
// the normal and reconstructs the bitangent with the baked UV handedness.
vec3 GetShadingNormal(vec2 uv)
{
	vec3 N = normalize(v_Normal);
	if (int(v_TexIndices.y) == 0)
		return N;

	vec3 T = v_Tangent;
	float tangentLengthSq = dot(T, T);
	if (tangentLengthSq < 1e-8)
		return N; // degenerate frame (no usable UVs on this mesh)
	T /= sqrt(tangentLengthSq);
	T = normalize(T - N * dot(N, T));
	vec3 B = cross(N, T) * v_TangentHandedness;

	vec3 sampled = SampleTexture(int(v_TexIndices.y), uv).xyz * 2.0 - 1.0;
	sampled.xy *= v_PBRParams.w;
	return normalize(T * sampled.x + B * sampled.y + N * sampled.z);
}

void main()
{
	vec2 uv = v_TexCoord * v_TilingFactor;

	// Albedo alpha comes from both the texture and the vertex color; discard fully transparent
	// pixels (3D is opaque-only, alpha-cutout style).
	vec4 albedoSample = SampleTexture(int(v_TexIndices.x), uv);
	float alpha = v_Color.a * albedoSample.a;
	if (alpha <= 1.0 / 255.0)
		discard;

	vec3 albedo = sRGBToLinear(v_Color.rgb) * sRGBToLinear(albedoSample.rgb);
	float metallic = saturate(v_PBRParams.x);
	float roughness = clamp(v_PBRParams.y, MinRoughness, 1.0);
	float ao = saturate(v_PBRParams.z);

	// Packed ORM map (R = occlusion, G = roughness, B = metallic) multiplies the factors;
	// slot 0 = none returns white, leaving the scalars untouched.
	vec3 orm = SampleTexture(int(v_TexIndices.z), uv).rgb;
	ao = saturate(ao * orm.r);
	roughness = clamp(roughness * orm.g, MinRoughness, 1.0);
	metallic = saturate(metallic * orm.b);

	vec3 N = GetShadingNormal(uv);
	vec3 V = u_CameraPosition.xyz - v_WorldPosition;
	V /= max(length(V), 1e-5);
	if (dot(N, V) < 0.0)
		N = -N; // surfaces are double-sided: light the face the viewer actually sees

	// Ambient fill from the hemisphere, occluded by the material's AO.
	vec3 color = albedo * mix(AmbientGround, AmbientSky, N.y * 0.5 + 0.5) * ao;

	// Directional: parallel rays, so only the entity's rotation matters.
	if (u_Directional.ColorAndEnabled.a > 0.0)
	{
		vec3 L = normalize(-u_Directional.DirectionAndIntensity.xyz);
		vec3 radiance = u_Directional.ColorAndEnabled.rgb * u_Directional.DirectionAndIntensity.w;
		color += DirectLighting(albedo, metallic, roughness, N, V, L, radiance);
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
		color += DirectLighting(albedo, metallic, roughness, N, V, L, radiance);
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
		color += DirectLighting(albedo, metallic, roughness, N, V, L, radiance);
	}

	// Emissive: sRGB color premultiplied by strength on the CPU, linearized here; the texture
	// (slot 0 = none -> white) modulates it. Added after lighting so it glows through the tonemap.
	vec3 emissive = sRGBToLinear(v_EmissiveColor) * sRGBToLinear(SampleTexture(int(v_TexIndices.w), uv).rgb);
	color += emissive;

	// Display transform. The camera's optional post chain works on display values, so the
	// 3D shader owns the tone mapping.
	o_Color = vec4(linearToSRGB(toneMapACES(color)), alpha);
	o_EntityID = v_EntityID;
}
