#pragma once

#include <string>
#include <vector>
#include <mutex>
#include <array>
#include <cstdint>

namespace Waffle {

	struct ConsoleMessage
	{
		enum class Level { Trace = 0, Info, Warn, Error, Critical };

		Level       LogLevel;
		std::string Message;
		std::string Timestamp;
		uint64_t    ID = 0;
	};

	class ConsolePanel
	{
	public:
		ConsolePanel();
		~ConsolePanel() = default;

		static void AddMessage(ConsoleMessage::Level level, const std::string& message);

		void OnImGuiRender();

	private:
		static std::vector<ConsoleMessage> s_Messages;
		static std::mutex                  s_MessageMutex;
		static uint64_t                    s_MessageRevision;

		void RefreshMessages();
		void RefreshFilter();
		void CopyVisibleMessages() const;

		std::vector<ConsoleMessage> m_Messages;
		std::vector<std::string> m_MessagePreviews;
		std::vector<size_t> m_VisibleMessages;
		std::array<size_t, 5> m_LevelCounts = {};
		std::array<bool, 5> m_ShowLevels = { true, true, true, true, true };
		uint64_t m_SnapshotRevision = UINT64_MAX;
		bool m_FilterDirty = true;
		bool m_ResetScroll = false;
		bool m_ScrollToBottom = false;
		bool m_AtBottom = true;

		bool m_AutoScroll = true;
		char m_FilterBuffer[256] = "";
	};

}
