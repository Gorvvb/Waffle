#pragma once

#include <string>
#include <filesystem>

#include <glm/glm.hpp>

namespace Waffle {

	struct ExportOptions
	{
		std::string ProjectName;
		std::filesystem::path ProjectPath;
		std::string AppName;
		std::string CustomIconPath;
		std::string SelectedScenePath;
		std::vector<std::string> SceneList;
		glm::vec3 Gravity = { 0.0f, -9.8f, 0.0f }; // 2D physics uses the Y component
	};

	class ProjectExporter
	{
	public:
		using ExportOptions = Waffle::ExportOptions;
		static bool ExportProject(const ExportOptions& options, std::string& outErrorMessage);
	};

}
