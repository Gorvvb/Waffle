#pragma once

#include <imgui/imgui.h>
#include <cstdio>
#include <string>

namespace Waffle::UI {

	namespace Theme {

		// Waffle amber, shared by primary actions and selection indicators.
		const ImVec4 Accent      = ImVec4(0.914f, 0.608f, 0.176f, 1.00f);
		const ImVec4 AccentHover = ImVec4(0.965f, 0.690f, 0.278f, 1.00f);
		const ImVec4 AccentWash  = ImVec4(0.914f, 0.608f, 0.176f, 0.14f);
		const ImVec4 OnAccent    = ImVec4(0.10f, 0.08f, 0.04f, 1.00f);

		// Semantic.
		const ImVec4 Danger      = ImVec4(0.72f, 0.24f, 0.24f, 1.00f);
		const ImVec4 DangerHover = ImVec4(0.88f, 0.32f, 0.32f, 1.00f);
		const ImVec4 Success     = ImVec4(0.32f, 0.78f, 0.44f, 1.00f);

		// Text tones.
		const ImVec4 Text      = ImVec4(0.91f, 0.92f, 0.94f, 1.00f);
		const ImVec4 TextDim   = ImVec4(0.56f, 0.59f, 0.64f, 1.00f);
		const ImVec4 TextFaint = ImVec4(0.40f, 0.43f, 0.48f, 1.00f);

		// Surfaces.
		const ImVec4 Panel     = ImVec4(0.13f, 0.14f, 0.165f, 1.00f);
		const ImVec4 PanelAlt  = ImVec4(0.18f, 0.195f, 0.225f, 1.00f);
		const ImVec4 Border    = ImVec4(0.21f, 0.23f, 0.27f, 0.60f);
		const ImVec4 BorderLit = ImVec4(0.28f, 0.30f, 0.36f, 0.90f);

		const float Rounding = 6.0f;

		inline ImU32 ToU32(const ImVec4& c) { return ImGui::ColorConvertFloat4ToU32(c); }
	}

	// Editor-only styling: the runtime and Hub keep their own presentation.
	inline void ApplyEditorTheme()
	{
		auto& style = ImGui::GetStyle();
		style.WindowPadding = ImVec2(12, 12);
		style.FramePadding = ImVec2(9, 5);
		style.ItemSpacing = ImVec2(8, 7);
		style.CellPadding = ImVec2(8, 6);
		style.WindowMinSize = ImVec2(220, 120);
		style.WindowRounding = 0;
		style.ChildRounding = 5;
		style.FrameRounding = 4;
		style.PopupRounding = 8;
		style.TabRounding = 4;
		style.ScrollbarSize = 11;
		style.FrameBorderSize = 0;
		style.TabBarBorderSize = 1;
		style.WindowTitleAlign = ImVec2(0, 0.5f);
		auto& colors = style.Colors;
		colors[ImGuiCol_WindowBg] = ImVec4(0.075f, 0.083f, 0.102f, 1);
		colors[ImGuiCol_ChildBg] = ImVec4(0.086f, 0.095f, 0.115f, 1);
		colors[ImGuiCol_PopupBg] = ImVec4(0.105f, 0.117f, 0.141f, 1);
		colors[ImGuiCol_Border] = Theme::Border;
		colors[ImGuiCol_FrameBg] = Theme::Panel;
		colors[ImGuiCol_FrameBgHovered] = Theme::PanelAlt;
		colors[ImGuiCol_Header] = Theme::AccentWash;
		colors[ImGuiCol_HeaderActive] = ImVec4(Theme::Accent.x, Theme::Accent.y, Theme::Accent.z, 0.24f);
		colors[ImGuiCol_TabSelected] = Theme::PanelAlt;
		colors[ImGuiCol_TabSelectedOverline] = Theme::Accent;
		colors[ImGuiCol_TabDimmedSelectedOverline] = Theme::TextFaint;
		colors[ImGuiCol_DockingPreview] = ImVec4(Theme::Accent.x, Theme::Accent.y, Theme::Accent.z, 0.28f);
	}

	inline void Tooltip(const char* text)
	{
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", text);
	}

	// Solid brand-accent button (primary action).
	inline bool AccentButton(const char* label, const ImVec2& size = ImVec2(0, 0))
	{
		ImGui::PushStyleColor(ImGuiCol_Button, Theme::Accent);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::AccentHover);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, Theme::AccentHover);
		ImGui::PushStyleColor(ImGuiCol_Text, Theme::OnAccent);
		bool clicked = ImGui::Button(label, size);
		ImGui::PopStyleColor(4);
		return clicked;
	}

	// Borderless button that lights up on hover (secondary action).
	inline bool GhostButton(const char* label, const ImVec2& size = ImVec2(0, 0))
	{
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::PanelAlt);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, Theme::Border);
		ImGui::PushStyleColor(ImGuiCol_Text, Theme::TextDim);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		ImGui::PushStyleColor(ImGuiCol_Border, Theme::Border);
		bool clicked = ImGui::Button(label, size);
		ImGui::PopStyleColor(5);
		ImGui::PopStyleVar();
		return clicked;
	}

	inline bool DangerButton(const char* label, const ImVec2& size = ImVec2(0, 0))
	{
		ImGui::PushStyleColor(ImGuiCol_Button, Theme::Danger);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::DangerHover);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, Theme::DangerHover);
		ImGui::PushStyleColor(ImGuiCol_Text, Theme::Text);
		bool clicked = ImGui::Button(label, size);
		ImGui::PopStyleColor(4);
		return clicked;
	}

	// Pill-style toggle: accent-washed when on, quiet when off.
	inline bool ToggleChip(const char* label, bool active, const ImVec2& size = ImVec2(0, 0))
	{
		if (active)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, Theme::AccentWash);
			ImGui::PushStyleColor(ImGuiCol_Text, Theme::Accent);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::AccentWash);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
			ImGui::PushStyleColor(ImGuiCol_Border, Theme::Accent);
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
			ImGui::PushStyleColor(ImGuiCol_Text, Theme::TextDim);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::PanelAlt);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
			ImGui::PushStyleColor(ImGuiCol_Border, Theme::Border);
		}
		bool clicked = ImGui::Button(label, size);
		ImGui::PopStyleVar();
		ImGui::PopStyleColor(4);
		return clicked;
	}

	// Small uppercase section heading with a thin rule underneath.
	inline void SectionLabel(const char* label, float afterGap = 6.0f)
	{
		ImGui::Dummy(ImVec2(0, 3.0f));
		ImGui::PushStyleColor(ImGuiCol_Text, Theme::TextDim);
		ImGui::SetWindowFontScale(0.88f);
		char buf[128];
		snprintf(buf, sizeof(buf), "%s", label);
		for (char* c = buf; *c; ++c)
			if (*c >= 'a' && *c <= 'z') *c = *c - 'a' + 'A';
		ImGui::TextUnformatted(buf);
		ImGui::SetWindowFontScale(1.0f);
		ImGui::PopStyleColor();

		ImVec2 p = ImGui::GetCursorScreenPos();
		ImVec2 w = ImGui::GetContentRegionAvail();
		ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w.x, p.y + 1.0f),
			Theme::ToU32(Theme::Border), 0.0f);
		ImGui::Dummy(ImVec2(0, 3.0f + afterGap));
	}

	// Small rounded info chip (drawn, not interactive); call inside a window layout - consumes one line.
	inline void Chip(const char* text, const ImVec4& tint, const char* id = "##chip")
	{
		ImGui::PushStyleColor(ImGuiCol_Text, tint);
		ImGui::Text("%s", text);
		ImGui::PopStyleColor();
		(void)id;
	}

	// Centred two-line empty state.
	inline void EmptyState(const char* line1, const char* line2)
	{
		const ImVec2 region = ImGui::GetContentRegionAvail();
		const float startX = ImGui::GetCursorPosX();
		ImGui::Dummy(ImVec2(0, region.y * 0.22f));
		auto line = [&](const char* text, const ImVec4& color) {
			const float width = ImGui::CalcTextSize(text).x;
			ImGui::SetCursorPosX(startX + (width < region.x ? (region.x - width) * 0.5f : 0));
			ImGui::PushStyleColor(ImGuiCol_Text, color);
			ImGui::PushTextWrapPos(startX + region.x);
			ImGui::TextUnformatted(text);
			ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
		};
		line(line1, Theme::TextDim);
		line(line2, Theme::TextFaint);
	}

}
