project "WaffleHub"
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
		"YAML_CPP_STATIC_DEFINE"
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
		"%{Includedir.yaml_cpp}"
	}

	links
	{
		"Waffle"
	}

	postbuildcommands
	{
		"{COPYDIR} \"../WaffleEditor/Resources\" \"%{cfg.targetdir}/Resources\"",
		"{COPYDIR} \"../WaffleEditor/Assets\" \"%{cfg.targetdir}/Assets\""
	}

	filter "system:windows"
		buildoptions { "/utf-8" }
		systemversion "latest"
		files { "../WaffleEditor/Resources/Icon.rc" }

	-- The exe loads shaderc_shared.dll through the engine's shader compilation;
	-- a player machine has neither the SDK nor it on PATH, so the DLL must
	-- sit next to the exe.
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
		kind "WindowedApp"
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

	filter { "system:windows", "configurations:Debug" }
		linkoptions { "/IGNORE:4099" }
		entrypoint "mainCRTStartup"

	filter { "system:windows", "configurations:Release" }
		linkoptions { "/IGNORE:4099" }
		entrypoint "mainCRTStartup"

	filter { "system:windows", "configurations:Dist" }
		linkoptions { "/IGNORE:4099" }
		entrypoint "mainCRTStartup"

	filter {}
