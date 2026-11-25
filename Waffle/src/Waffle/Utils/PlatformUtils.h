#pragma once

#include <string>
#include <filesystem>

namespace Waffle {

	// std::filesystem::path stores wchar_t on Windows and char elsewhere; drag-drop
	// payloads carry path-native strings, so decode them with this type.
	using PathChar = std::filesystem::path::value_type;

	class FileDialogs
	{
	public:
		// These returns empty string if the dialog is cancelled
		static std::string OpenFile(const char* filter);
		static std::string SaveFile(const char* filter);
		static std::string OpenFolder(const char* initialFolder = "");
	};

	class PlatformUtils
	{
	public:
		static void OpenFileInEditor(const std::string& filepath);

		// Absolute path of the running executable; empty when the OS query fails.
		static std::filesystem::path GetExecutablePath();

		// Opens the platform file manager with `target` revealed (best effort; no-op when unsupported).
		static void RevealInFileManager(const std::filesystem::path& target);

		// Starts `executable` detached with `args` (a raw argument string, quoted by the caller)
		// and `workingDir` (empty = inherit). Returns false when the process could not start.
		static bool LaunchProcess(const std::filesystem::path& executable, const std::string& args,
			const std::filesystem::path& workingDir = {});
	};
}
