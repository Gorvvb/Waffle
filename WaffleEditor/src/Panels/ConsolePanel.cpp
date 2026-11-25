#include "wfpch.h"
#include "ConsolePanel.h"
#include "../EditorTheme.h"

#include <imgui/imgui.h>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <algorithm>
#include <cctype>

namespace Waffle {

	namespace {

		constexpr size_t MaxConsoleMessages = 1000;
		constexpr const char* LevelNames[] = { "Trace", "Info", "Warn", "Error", "Critical" };

		ImVec4 LevelColor(size_t level)
		{
			switch (level)
			{
				case 0: return UI::Theme::TextDim;
				case 1: return ImVec4(0.53f, 0.76f, 0.95f, 1.0f);
				case 2: return UI::Theme::Accent;
				case 3: return ImVec4(0.95f, 0.47f, 0.49f, 1.0f);
				case 4: return ImVec4(1.0f, 0.63f, 0.65f, 1.0f);
				default: return UI::Theme::Text;
			}
		}

		bool ContainsIgnoreCase(const std::string& text, const char* query)
		{
			return std::search(text.begin(), text.end(), query, query + std::char_traits<char>::length(query),
				[](unsigned char left, unsigned char right) { return std::tolower(left) == std::tolower(right); }) != text.end();
		}

	}

	std::vector<ConsoleMessage> ConsolePanel::s_Messages;
	std::mutex ConsolePanel::s_MessageMutex;
	uint64_t ConsolePanel::s_MessageRevision = 0;

	ConsolePanel::ConsolePanel() = default;

	void ConsolePanel::AddMessage(ConsoleMessage::Level level, const std::string& message)
	{
		auto now = std::chrono::system_clock::now();
		auto inTime = std::chrono::system_clock::to_time_t(now);
		tm timeInfo = {};
#if defined(WF_PLATFORM_WINDOWS)
		localtime_s(&timeInfo, &inTime);
#else
		localtime_r(&inTime, &timeInfo);
#endif
		std::stringstream timestamp;
		timestamp << std::put_time(&timeInfo, "%H:%M:%S");

		std::lock_guard<std::mutex> lock(s_MessageMutex);
		s_Messages.push_back({ level, message, timestamp.str(), ++s_MessageRevision });
		if (s_Messages.size() > MaxConsoleMessages)
			s_Messages.erase(s_Messages.begin());
	}

	void ConsolePanel::RefreshMessages()
	{
		{
			std::lock_guard<std::mutex> lock(s_MessageMutex);
			if (m_SnapshotRevision == s_MessageRevision)
				return;
			// Only copy when producers change the log, and release the mutex before rendering.
			m_Messages = s_Messages;
			m_SnapshotRevision = s_MessageRevision;
		}

		m_LevelCounts.fill(0);
		m_MessagePreviews.clear();
		m_MessagePreviews.reserve(m_Messages.size());
		for (const auto& message : m_Messages)
		{
			const size_t level = static_cast<size_t>(message.LogLevel);
			if (level < m_LevelCounts.size())
				++m_LevelCounts[level];
			// Keep every row one line tall so the clipper can skip offscreen messages.
			std::string preview = message.Message;
			for (char& character : preview)
				if (character == '\n' || character == '\r' || character == '\t')
					character = ' ';
			m_MessagePreviews.push_back(std::move(preview));
		}
		m_FilterDirty = true;
	}

	void ConsolePanel::RefreshFilter()
	{
		if (!m_FilterDirty)
			return;

		m_VisibleMessages.clear();
		m_VisibleMessages.reserve(m_Messages.size());
		for (size_t index = 0; index < m_Messages.size(); ++index)
		{
			const auto& message = m_Messages[index];
			const size_t level = static_cast<size_t>(message.LogLevel);
			if (level >= m_ShowLevels.size() || !m_ShowLevels[level])
				continue;
			if (m_FilterBuffer[0] && !ContainsIgnoreCase(message.Message, m_FilterBuffer)
				&& !ContainsIgnoreCase(message.Timestamp, m_FilterBuffer)
				&& !ContainsIgnoreCase(LevelNames[level], m_FilterBuffer))
				continue;
			m_VisibleMessages.push_back(index);
		}
		m_FilterDirty = false;
	}

	void ConsolePanel::CopyVisibleMessages() const
	{
		std::ostringstream text;
		for (size_t index : m_VisibleMessages)
		{
			const auto& message = m_Messages[index];
			text << '[' << message.Timestamp << "] [" << LevelNames[static_cast<size_t>(message.LogLevel)]
				<< "] " << message.Message << '\n';
		}
		ImGui::SetClipboardText(text.str().c_str());
	}

	void ConsolePanel::OnImGuiRender()
	{
		if (!ImGui::Begin("Console"))
		{
			ImGui::End();
			return;
		}
		RefreshMessages();

		const bool narrowToolbar = ImGui::GetContentRegionAvail().x < 380.0f;
		ImGui::SetNextItemWidth(narrowToolbar ? -1.0f : ImGui::GetContentRegionAvail().x - 176.0f);
		if (ImGui::InputTextWithHint("##ConsoleSearch", "Search messages, level or time...", m_FilterBuffer, sizeof(m_FilterBuffer)))
		{
			m_FilterDirty = true;
			m_ResetScroll = true;
		}
		if (!narrowToolbar)
			ImGui::SameLine();

		RefreshFilter();
		ImGui::BeginDisabled(m_VisibleMessages.empty());
		if (UI::GhostButton("Copy visible"))
			CopyVisibleMessages();
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(m_Messages.empty());
		if (UI::GhostButton("Clear"))
		{
			{
				std::lock_guard<std::mutex> lock(s_MessageMutex);
				s_Messages.clear();
				++s_MessageRevision;
			}
			RefreshMessages();
			m_ResetScroll = true;
		}
		ImGui::EndDisabled();

		for (size_t level = 0; level < m_ShowLevels.size(); ++level)
		{
			char label[48];
			snprintf(label, sizeof(label), "%s %zu", LevelNames[level], m_LevelCounts[level]);
			if (level > 0)
			{
				const float chipWidth = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
				if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + chipWidth
					<= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
					ImGui::SameLine();
			}
			ImGui::PushID(static_cast<int>(level));
			if (UI::ToggleChip(label, m_ShowLevels[level]))
			{
				m_ShowLevels[level] = !m_ShowLevels[level];
				m_FilterDirty = true;
				m_ResetScroll = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s: %zu messages. Click to show or hide this level.", LevelNames[level], m_LevelCounts[level]);
			ImGui::PopID();
		}
		RefreshFilter();

		ImGui::Spacing();
		const bool narrowFooter = ImGui::GetContentRegionAvail().x < 430.0f;
		const float footerHeight = ImGui::GetFrameHeightWithSpacing() * (narrowFooter ? 2.0f : 1.0f);
		const float logHeight = (std::max)(1.0f, ImGui::GetContentRegionAvail().y - footerHeight);
		ImGui::PushStyleColor(ImGuiCol_ChildBg, UI::Theme::Panel);
		ImGui::BeginChild("##ConsoleMessages", ImVec2(0, logHeight), ImGuiChildFlags_Borders);
		const bool wasAtBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
		const bool scrollingUp = ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel > 0.0f;

		if (m_VisibleMessages.empty())
		{
			if (m_Messages.empty())
				UI::EmptyState("Your workspace is quiet", "Editor and runtime messages appear here.");
			else
			{
				UI::EmptyState("No matching messages", "Try another search or enable more log levels.");
				if (UI::GhostButton("Reset filters"))
				{
					m_FilterBuffer[0] = '\0';
					m_ShowLevels.fill(true);
					m_FilterDirty = true;
					m_ResetScroll = true;
				}
			}
		}
		else if (ImGui::BeginTable("##ConsoleLogTable", 3,
			ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV))
		{
			ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("00:00:00").x + 8.0f);
			ImGui::TableSetupColumn("Level", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Critical").x + 8.0f);
			ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableHeadersRow();

			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(m_VisibleMessages.size()));
			while (clipper.Step())
			{
				for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
				{
					const size_t index = m_VisibleMessages[row];
					const auto& message = m_Messages[index];
					const size_t level = static_cast<size_t>(message.LogLevel);
					ImGui::PushID(static_cast<int>(message.ID >> 32));
					ImGui::PushID(static_cast<int>(message.ID & 0xffffffff));
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextColored(UI::Theme::TextFaint, "%s", message.Timestamp.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(LevelColor(level), "%s", LevelNames[level]);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(m_MessagePreviews[index].c_str());
					if (ImGui::IsItemHovered())
					{
						if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
							ImGui::SetClipboardText(message.Message.c_str());
						ImGui::BeginTooltip();
						ImGui::PushTextWrapPos(ImGui::GetFontSize() * 42.0f);
						ImGui::TextColored(UI::Theme::TextDim, "%s / %s", message.Timestamp.c_str(), LevelNames[level]);
						ImGui::TextUnformatted(message.Message.c_str());
						ImGui::Separator();
						ImGui::TextDisabled("Double-click to copy. Right-click for actions.");
						ImGui::PopTextWrapPos();
						ImGui::EndTooltip();
					}
					if (ImGui::BeginPopupContextItem("##MessageActions"))
					{
						if (ImGui::MenuItem("Copy message"))
							ImGui::SetClipboardText(message.Message.c_str());
						if (ImGui::MenuItem("Show only this level"))
						{
							m_ShowLevels.fill(false);
							m_ShowLevels[level] = true;
							m_FilterDirty = true;
							m_ResetScroll = true;
						}
						ImGui::EndPopup();
					}
					ImGui::PopID();
					ImGui::PopID();
				}
			}
			ImGui::EndTable();
		}

		m_AtBottom = wasAtBottom;
		if (m_ScrollToBottom || (m_AutoScroll && wasAtBottom && !scrollingUp && !m_ResetScroll))
		{
			ImGui::SetScrollY(ImGui::GetCursorPosY());
			m_ScrollToBottom = false;
			m_AtBottom = true;
		}
		else if (m_ResetScroll)
			ImGui::SetScrollY(0.0f);
		m_ResetScroll = false;
		ImGui::EndChild();
		ImGui::PopStyleColor();

		ImGui::AlignTextToFramePadding();
		ImGui::TextColored(UI::Theme::TextDim, "%zu shown / %zu total", m_VisibleMessages.size(), m_Messages.size());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("The latest %zu messages are retained. Copy visible exports the current search and level filters.", MaxConsoleMessages);
		if (!narrowFooter)
			ImGui::SameLine();
		if (ImGui::Checkbox("Auto-scroll", &m_AutoScroll) && m_AutoScroll)
			m_ScrollToBottom = true;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Follow new messages at the bottom. Scrolling up pauses following until you return to the bottom.");
		ImGui::SameLine();
		ImGui::BeginDisabled(m_VisibleMessages.empty());
		if (UI::GhostButton(m_AutoScroll && !m_AtBottom ? "Resume" : "Latest"))
			m_ScrollToBottom = true;
		ImGui::EndDisabled();

		ImGui::End();
	}

}
