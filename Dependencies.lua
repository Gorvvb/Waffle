-- Waffle Dependencies

VULKAN_SDK = os.getenv("VULKAN_SDK")

-- Linux can fall back to the distro's system Vulkan packages when the SDK env var is absent.
if (not VULKAN_SDK or VULKAN_SDK == "") and os.target() ~= "windows" then
	VULKAN_SDK = "/usr"
end

Includedir = {}

Includedir["GLFW"] = "%{wks.location}/Waffle/vendor/GLFW/include"
Includedir["GLAD"] = "%{wks.location}/Waffle/vendor/GLAD/include"
Includedir["Box2D"] = "%{wks.location}/Waffle/vendor/Box2D/include"
Includedir["Jolt"] = "%{wks.location}/Waffle/vendor/JoltPhysics"
Includedir["ImGui"] = "%{wks.location}/Waffle/vendor/imgui"
Includedir["glm"] = "%{wks.location}/Waffle/vendor/glm"
Includedir["stb_image"] = "%{wks.location}/Waffle/vendor/stb_image"
Includedir["tinyobjloader"] = "%{wks.location}/Waffle/vendor/tinyobjloader"
Includedir["entt"] = "%{wks.location}/Waffle/vendor/entt/include"
Includedir["yaml_cpp"] = "%{wks.location}/Waffle/vendor/yaml-cpp/include"
Includedir["ImGuizmo"] = "%{wks.location}/Waffle/vendor/ImGuizmo/src"
Includedir["miniaudio"] = "%{wks.location}/Waffle/vendor/miniaudio"
Includedir["DotNetHost"] = "%{wks.location}/Waffle/vendor/dotnet-host"

Includedir["VulkanSDK"] = "%{VULKAN_SDK}/Include"
Includedir["shaderc"] = "%{VULKAN_SDK}/Include/shaderc/"
Includedir["SPIRV_Cross"] = "%{VULKAN_SDK}/Include/SPIRV-Cross"

Librarydir = {}

Library = {}

if os.target() == "windows" then
	Includedir["VulkanSDK"] = "%{VULKAN_SDK}/Include"
	Includedir["shaderc"] = "%{VULKAN_SDK}/Include/shaderc/"
	Includedir["SPIRV_Cross"] = "%{VULKAN_SDK}/Include/SPIRV-Cross"

	Librarydir["VulkanSDK"] = "%{VULKAN_SDK}/Lib"

	-- Full import-library paths - the SDK dir is not on the linker's default path.
	Library["Vulkan"] = "%{Librarydir.VulkanSDK}/vulkan-1.lib"
	Library["VulkanUtils"] = "%{Librarydir.VulkanSDK}/VkLayer_utils.lib"

	Library["ShaderC_Debug"] = "%{Librarydir.VulkanSDK}/shaderc_sharedd.lib"
	Library["SPIRV_Cross_Debug"] = "%{Librarydir.VulkanSDK}/spirv-cross-cored.lib"
	Library["SPIRV_Cross_GLSL_Debug"] = "%{Librarydir.VulkanSDK}/spirv-cross-glsld.lib"
	Library["SPIRV_Tools_Debug"] = "%{Librarydir.VulkanSDK}/SPIRV-Toolsd.lib"

	Library["ShaderC_Release"] = "%{Librarydir.VulkanSDK}/shaderc_shared.lib"
	Library["SPIRV_Cross_Release"] = "%{Librarydir.VulkanSDK}/spirv-cross-core.lib"
	Library["SPIRV_Cross_GLSL_Release"] = "%{Librarydir.VulkanSDK}/spirv-cross-glsl.lib"
else
	-- POSIX layout: lowercase include/lib, and -l style names resolved through libdirs.
	Includedir["VulkanSDK"] = "%{VULKAN_SDK}/include"
	Includedir["shaderc"] = "%{VULKAN_SDK}/include/shaderc/"
	Includedir["SPIRV_Cross"] = "%{VULKAN_SDK}/include/SPIRV-Cross"

	Librarydir["VulkanSDK"] = "%{VULKAN_SDK}/lib"

	Library["Vulkan"] = "vulkan"

	-- The Linux SDK ships release-only shared archives; use them for every config.
	Library["ShaderC_Debug"] = "shaderc_shared"
	Library["SPIRV_Cross_Debug"] = "spirv-cross-core"
	Library["SPIRV_Cross_GLSL_Debug"] = "spirv-cross-glsl"

	Library["ShaderC_Release"] = "shaderc_shared"
	Library["SPIRV_Cross_Release"] = "spirv-cross-core"
	Library["SPIRV_Cross_GLSL_Release"] = "spirv-cross-glsl"
end
