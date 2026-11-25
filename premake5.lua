include "./vendor/premake/premake_customization/solution_items.lua"
include "Dependencies.lua"

workspace "Waffle"
	architecture "x64"
	startproject "WaffleHub"

	configurations
	{
		"Debug",
		"Release",
		"Dist"
	}

	solution_items
	{
		".editorconfig"
	}

	multiprocessorcompile "On"

	-- MSVC warning numbers; other toolchains don't know them.
	filter "system:windows"
		disablewarnings
		{
			"4996",
			"4005"
		}
	filter {}

outputdir = "%{cfg.buildcfg}-%{cfg.system}-%{cfg.architecture}"

group "Dependencies"
	include "vendor/premake"
	include "Waffle/vendor/Box2D"
	include "Waffle/vendor/JoltPhysics"
	include "Waffle/vendor/GLFW"
	include "Waffle/vendor/GLAD"
	include "Waffle/vendor/imgui"
	include "Waffle/vendor/yaml-cpp"
group ""

include "Waffle"
include "WaffleHub"
include "WaffleEditor"
include "WafflePlayer"
include "Tests"