project "WaffleEditor"
	language "C++"
	cppdialect "C++20"
	staticruntime "off"

	targetdir ("%{wks.location}/bin/" .. outputdir .. "/%{prj.name}")
	objdir ("%{wks.location}/bin-int/" .. outputdir .. "/%{prj.name}")

	files
	{
		"src/**.h",
		"src/**.cpp"
	}

	defines
	{
		"YAML_CPP_STATIC_DEFINE",
		"NOMINMAX" -- windows.h min/max macros break glm::max in Components.h and friends
	}

	includedirs
	{
		"%{wks.location}/Waffle/vendor/spdlog/include",
		"%{wks.location}/Waffle/src",
		"%{wks.location}/Waffle/vendor",
		"%{Includedir.GLFW}",
		"%{Includedir.GLAD}",
		"%{Includedir.glm}",
		"%{Includedir.entt}",
		"%{Includedir.ImGui}",
		"%{Includedir.ImGuizmo}",
		"%{Includedir.yaml_cpp}"
	}

	links
	{
		"Waffle"
	}

	postbuildcommands
	{
		"{COPYDIR} \"Assets\" \"%{cfg.targetdir}/Assets\"",
		"{COPYDIR} \"Resources\" \"%{cfg.targetdir}/Resources\"",
		"{COPYFILE} \"imgui.ini\" \"%{cfg.targetdir}/imgui.ini\""
	}

	filter "system:windows"
		buildoptions { "/utf-8" }
		systemversion "latest"
		files { "Resources/Icon.rc" }

	-- shaderc_shared.dll must ship next to the exe (players don't have the Vulkan SDK).
	local shadercDll = os.getenv("VULKAN_SDK")
	shadercDll = shadercDll and (shadercDll .. "/Bin/shaderc_shared.dll") or nil
	if shadercDll and os.isfile(shadercDll) then
		postbuildcommands
		{
			"{COPYFILE} \"" .. shadercDll .. "\" \"%{cfg.targetdir}/shaderc_shared.dll\""
		}
	end

	filter "system:linux"
		pic "on"
		libdirs { "%{Librarydir.VulkanSDK}" }
		-- Exports and the copied shaderc archive sit next to the exe.
		linkoptions { "-Wl,-rpath,'$$ORIGIN'" }
		local shadercSo = os.getenv("VULKAN_SDK")
		shadercSo = shadercSo and (shadercSo .. "/lib/libshaderc_shared.so") or nil
		if shadercSo and os.isfile(shadercSo) then
			postbuildcommands
			{
				"{COPYFILE} \"" .. shadercSo .. "\" \"%{cfg.targetdir}/libshaderc_shared.so\""
			}
		end

	filter {}

	filter "configurations:Debug"
		kind "ConsoleApp"
		defines "WF_DEBUG"
		runtime "Debug"
		symbols "on"

	filter "configurations:Release"
		kind "WindowedApp"
		defines "WF_RELEASE"
		runtime "Release"
		optimize "on"

	filter "configurations:Dist"
		kind "WindowedApp"
		defines "WF_DIST"
		runtime "Release"
		optimize "on"

	-- MSVC-only: silence the static-lib PDB noise; WindowedApp hides the console via mainCRTStartup.
	filter { "system:windows", "configurations:Debug" }
		linkoptions { "/IGNORE:4099" }

	filter { "system:windows", "configurations:Release" }
		linkoptions { "/IGNORE:4099" }
		entrypoint "mainCRTStartup"

	filter { "system:windows", "configurations:Dist" }
		linkoptions { "/IGNORE:4099" }
		entrypoint "mainCRTStartup"

	filter {}
