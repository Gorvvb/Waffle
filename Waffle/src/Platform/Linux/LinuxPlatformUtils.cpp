#include "wfpch.h"
#include "Waffle/Utils/PlatformUtils.h"

#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <sys/wait.h>

namespace Waffle {

	namespace {

		// Single-quotes `s` for /bin/sh; the only literal needing care inside '...' is the quote itself.
		void ShellQuoteTo(std::string& out, const std::string& s)
		{
			out.push_back('\'');
			for (char c : s)
			{
				if (c == '\'')
					out.append("'\\''");
				else
					out.push_back(c);
			}
			out.push_back('\'');
		}

		bool HasCommand(const char* command)
		{
			std::string check = std::string("command -v ") + command + " >/dev/null 2>&1";
			return std::system(check.c_str()) == 0;
		}

		// Runs `commandLine` and returns its first stdout line ("" when it fails or is cancelled).
		std::string ReadCommandOutput(const std::string& commandLine)
		{
			FILE* pipe = popen((commandLine + " 2>/dev/null").c_str(), "r");
			if (!pipe)
				return std::string();

			std::string result;
			char buffer[4096];
			while (fgets(buffer, sizeof(buffer), pipe))
			{
				result.append(buffer);
				if (result.find('\n') != std::string::npos)
					break;
			}

			int status = pclose(pipe);
			if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
				return std::string(); // dialog cancelled or helper missing

			// Trim the trailing newline (and any stray carriage return).
			while (!result.empty() && (result.back() == '\n' || result.back() == '\r'))
				result.pop_back();
			return result;
		}

		// Splits a Windows-style double-null filter ("Name\0*.a;*.b\0Name2\0*.c\0")
		// into (name, patterns) pairs so the Linux helpers can rebuild it.
		struct FilterPair { std::string Name; std::string Patterns; };
		std::vector<FilterPair> ParseFilter(const char* filter)
		{
			std::vector<FilterPair> pairs;
			if (!filter)
				return pairs;

			const char* p = filter;
			while (*p)
			{
				FilterPair pair;
				pair.Name = p;
				p += strlen(p) + 1;
				if (!*p)
					break;
				pair.Patterns = p;
				p += strlen(p) + 1;
				// Zenity wants space-separated globs; Windows filter chains use ';'.
				for (char& c : pair.Patterns)
				{
					if (c == ';')
						c = ' ';
				}
				pairs.push_back(std::move(pair));
			}
			return pairs;
		}

		void AppendZenityFilters(std::string& cmd, const std::vector<FilterPair>& pairs)
		{
			for (const auto& pair : pairs)
			{
				cmd += " --file-filter=";
				ShellQuoteTo(cmd, pair.Name + " | " + pair.Patterns);
			}
			// A trailing catch-all keeps every file reachable even with filters active.
			cmd += " --file-filter='All files | *'";
		}

		// Initial directory for the dialog helpers; prefers `initialFolder`, else <cwd>/projects like the Windows dialogs.
		std::string InitialDialogDir(const char* initialFolder)
		{
			std::filesystem::path initPath = (initialFolder && *initialFolder)
				? std::filesystem::path(initialFolder)
				: std::filesystem::current_path() / "projects";
			std::error_code ec;
			if (!std::filesystem::exists(initPath, ec))
				initPath = std::filesystem::current_path();
			return initPath.string();
		}

	}

	std::string FileDialogs::OpenFile(const char* filter)
	{
		std::string dir = InitialDialogDir(nullptr);
		if (HasCommand("zenity"))
		{
			std::string cmd = "zenity --file-selection --modal --title='Open File'";
			AppendZenityFilters(cmd, ParseFilter(filter));
			cmd += " --filename=";
			ShellQuoteTo(cmd, dir + "/");
			return ReadCommandOutput(cmd);
		}
		if (HasCommand("kdialog"))
		{
			auto pairs = ParseFilter(filter);
			std::string cmd = "kdialog --title 'Open File' --getopenfilename ";
			ShellQuoteTo(cmd, dir);
			cmd += " ";
			ShellQuoteTo(cmd, pairs.empty() ? "*" : pairs.front().Patterns);
			return ReadCommandOutput(cmd);
		}
		WF_CORE_WARN("No file dialog helper found (install zenity or kdialog)");
		return std::string();
	}

	std::string FileDialogs::SaveFile(const char* filter)
	{
		std::string dir = InitialDialogDir(nullptr);
		if (HasCommand("zenity"))
		{
			std::string cmd = "zenity --file-selection --modal --save --confirm-overwrite --title='Save File'";
			AppendZenityFilters(cmd, ParseFilter(filter));
			cmd += " --filename=";
			ShellQuoteTo(cmd, dir + "/");
			return ReadCommandOutput(cmd);
		}
		if (HasCommand("kdialog"))
		{
			auto pairs = ParseFilter(filter);
			std::string cmd = "kdialog --title 'Save File' --getsavefilename ";
			ShellQuoteTo(cmd, dir);
			cmd += " ";
			ShellQuoteTo(cmd, pairs.empty() ? "*" : pairs.front().Patterns);
			return ReadCommandOutput(cmd);
		}
		WF_CORE_WARN("No file dialog helper found (install zenity or kdialog)");
		return std::string();
	}

	std::string FileDialogs::OpenFolder(const char* initialFolder)
	{
		std::string dir = InitialDialogDir(initialFolder);
		if (HasCommand("zenity"))
		{
			std::string cmd = "zenity --file-selection --modal --directory --title='Open Folder' --filename=";
			ShellQuoteTo(cmd, dir + "/");
			return ReadCommandOutput(cmd);
		}
		if (HasCommand("kdialog"))
		{
			std::string cmd = "kdialog --title 'Open Folder' --getexistingdirectory ";
			ShellQuoteTo(cmd, dir);
			return ReadCommandOutput(cmd);
		}
		WF_CORE_WARN("No file dialog helper found (install zenity or kdialog)");
		return std::string();
	}

	void PlatformUtils::OpenFileInEditor(const std::string& filepath)
	{
		std::filesystem::path absPath = std::filesystem::absolute(filepath);
		std::string quoted = "'" + absPath.string() + "'";

		// VS Code first (the Windows build's primary target), then the desktop default.
		if (HasCommand("code"))
		{
			std::string cmd = "code " + quoted + " >/dev/null 2>&1 &";
			if (std::system(cmd.c_str()) == 0)
				return;
		}
		std::string cmd = "xdg-open " + quoted + " >/dev/null 2>&1 &";
		std::system(cmd.c_str());
	}

	std::filesystem::path PlatformUtils::GetExecutablePath()
	{
		char buffer[4096];
		ssize_t length = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
		if (length <= 0)
			return {};
		buffer[length] = '\0';
		return std::filesystem::path(buffer);
	}

	void PlatformUtils::RevealInFileManager(const std::filesystem::path& target)
	{
		std::filesystem::path abs = std::filesystem::absolute(target);

		// org.freedesktop.FileManager1 selects the item in Nautilus/Dolphin; fall back to opening its folder.
		std::string cmd = "dbus-send --session --dest=org.freedesktop.FileManager1 "
			"--type=method_call /org/freedesktop/FileManager1 org.freedesktop.FileManager1.ShowItems "
			"array:string:";
		ShellQuoteTo(cmd, "file://" + abs.string());
		cmd += " string: >/dev/null 2>&1";
		if (std::system(cmd.c_str()) == 0)
			return;

		std::string open = "xdg-open ";
		ShellQuoteTo(open, abs.parent_path().string());
		open += " >/dev/null 2>&1 &";
		std::system(open.c_str());
	}

	bool PlatformUtils::LaunchProcess(const std::filesystem::path& executable, const std::string& args,
		const std::filesystem::path& workingDir)
	{
		// Detached child via /bin/sh so the quoted argument string keeps Windows semantics.
		std::string commandLine;
		ShellQuoteTo(commandLine, std::filesystem::absolute(executable).string());
		if (!args.empty())
		{
			commandLine.push_back(' ');
			commandLine.append(args);
		}

		pid_t pid = fork();
		if (pid < 0)
			return false;
		if (pid == 0)
		{
			setsid(); // outlive the launching process
			if (!workingDir.empty())
			{
				if (chdir(workingDir.c_str()) != 0)
					_exit(127);
			}
			execl("/bin/sh", "sh", "-c", commandLine.c_str(), static_cast<char*>(nullptr));
			_exit(127); // only reached when exec fails
		}

		// Reap the (short-lived) shell without ever blocking on the launched app.
		int status = 0;
		waitpid(pid, &status, WNOHANG);
		return true;
	}
}
