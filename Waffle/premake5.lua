project "Waffle"
	kind "StaticLib"
	language "C++"
	cppdialect "C++20"
	staticruntime "off"

	targetdir ("%{wks.location}/bin/" .. outputdir .. "/%{prj.name}")
	objdir ("%{wks.location}/bin-int/" .. outputdir .. "/%{prj.name}")

	pchheader "wfpch.h"
	pchsource "src/wfpch.cpp"

	files
	{
		"src/**.h",
		"src/**.cpp",
		"vendor/stb_image/**.h",
		"vendor/stb_image/**.cpp",
		"vendor/tinyobjloader/**.h",
		"vendor/tinyobjloader/**.cc",
		"vendor/glm/glm/**.hpp",
		"vendor/glm/glm/**.inl",

		"vendor/ImGuizmo/src/ImGuizmo.h",
		"vendor/ImGuizmo/src/ImGuizmo.cpp",
	}

	-- Platform layers are per-OS: the other platform's sources cannot even parse here.
	filter "system:windows"
		removefiles { "src/Platform/Linux/**" }

	filter "system:linux"
		removefiles { "src/Platform/Windows/**" }

	filter {}

	defines
	{
		"_CRT_SECURE_NO_WARNINGS",
		"VK_NO_PROTOTYPES",
		"GLFW_INCLUDE_NONE",
		"YAML_CPP_STATIC_DEFINE",
		"NOMINMAX", -- Windows.h min/max macros would silently rewrite Jolt's inline min(/max( calls in engine TUs
		-- Jolt settings are PUBLIC in CMake; these must match Waffle/vendor/JoltPhysics/premake5.lua.
		"JPH_DISABLE_CUSTOM_ALLOCATOR"
	}

	includedirs
	{
		"src",
		"vendor/spdlog/include",
		"%{Includedir.Box2D}",
		"%{Includedir.Jolt}",
		"%{Includedir.GLFW}",
		"%{Includedir.GLAD}",
		"%{Includedir.ImGui}",
		"%{Includedir.glm}",
		"%{Includedir.stb_image}",
		"%{Includedir.tinyobjloader}",
		"%{Includedir.entt}",
		"%{Includedir.yaml_cpp}",
		"%{Includedir.ImGuizmo}",
		"%{Includedir.miniaudio}",
		"%{Includedir.DotNetHost}",
		"%{Includedir.VulkanSDK}"
	}

	links
	{
		"Box2D",
		"Jolt",
		"GLFW",
		"GLAD",
		"ImGui",
		"yaml-cpp",
		"%{Library.Vulkan}"
	}

	-- Static libs propagate their links, so the window/input system dependencies live here.
	filter "system:windows"
		links { "opengl32.lib" }

	filter "system:linux"
		pic "on"
		links { "GL", "X11", "Xrandr", "Xi", "Xcursor", "Xinerama", "pthread", "dl" }
		libdirs { "%{Librarydir.VulkanSDK}" }

	filter {}

	filter "system:windows"
		buildoptions { "/utf-8" }
		systemversion "latest"

	filter {}

	filter "configurations:Debug"
		defines
		{
			"WF_DEBUG",
			"JPH_DEBUG",
			"JPH_FLOATING_POINT_EXCEPTIONS_ENABLED",
			"JPH_DEBUG_RENDERER",
			"JPH_PROFILE_ENABLED"
		}
		runtime "Debug"
		symbols "on"

	filter "configurations:Release"
		defines
		{
			"WF_RELEASE",
			"JPH_FLOATING_POINT_EXCEPTIONS_ENABLED",
			"JPH_DEBUG_RENDERER",
			"JPH_PROFILE_ENABLED"
		}
		runtime "Release"
		optimize "on"

	filter "configurations:Dist"
		defines "WF_DIST"
		runtime "Release"
		optimize "on"
		symbols "off"

	-- shaderc + SPIRV-Cross for runtime shader compilation; per-config names resolve in Dependencies.lua.
	filter { "system:windows", "configurations:Debug" }
		linkoptions { "/IGNORE:4099", "/IGNORE:4006" }
		links
		{
			"%{Library.ShaderC_Debug}",
			"%{Library.SPIRV_Cross_Debug}",
			"%{Library.SPIRV_Cross_GLSL_Debug}"
		}

	filter { "system:windows", "configurations:Release" }
		linkoptions { "/IGNORE:4099", "/IGNORE:4006" }
		links
		{
			"%{Library.ShaderC_Release}",
			"%{Library.SPIRV_Cross_Release}",
			"%{Library.SPIRV_Cross_GLSL_Release}"
		}

	filter { "system:windows", "configurations:Dist" }
		linkoptions { "/IGNORE:4099", "/IGNORE:4006" }
		links
		{
			"%{Library.ShaderC_Release}",
			"%{Library.SPIRV_Cross_Release}",
			"%{Library.SPIRV_Cross_GLSL_Release}"
		}

	filter { "system:linux", "configurations:Debug" }
		links
		{
			"%{Library.ShaderC_Debug}",
			"%{Library.SPIRV_Cross_Debug}",
			"%{Library.SPIRV_Cross_GLSL_Debug}"
		}

	filter { "system:linux", "configurations:Release" }
		links
		{
			"%{Library.ShaderC_Release}",
			"%{Library.SPIRV_Cross_Release}",
			"%{Library.SPIRV_Cross_GLSL_Release}"
		}

	filter { "system:linux", "configurations:Dist" }
		links
		{
			"%{Library.ShaderC_Release}",
			"%{Library.SPIRV_Cross_Release}",
			"%{Library.SPIRV_Cross_GLSL_Release}"
		}

	filter "files:vendor/ImGuizmo/src/**.cpp"
		enablepch "Off"

	filter "files:vendor/tinyobjloader/**.cc"
		enablepch "Off"

	filter "files:vendor/lua/**.c"
		enablepch "Off"

	filter {}
