#include "DrawHotkey.hpp"

namespace YimMenu
{
	void DrawHotkey(CommandLink* link, std::string_view label)
	{
		ImGui::PushID(link);

		ImGui::Button(label.data());

		bool active = ImGui::IsItemActive();

		if (active)
		{
			HotkeySystem::SetBeingModifed(true);
			g_HotkeySystem.CreateHotkey(link->m_Chain);
		}

		ImGui::SameLine(250);
		ImGui::BeginGroup();

		if (link->m_Chain.empty())
		{
			if (active)
				ImGui::Text("Press any button...");
			else
				ImGui::Text("No hotkey assigned");
		}
		else
		{
			ImGui::PushItemWidth(35);
			int i = 0;
			for (auto key : link->m_Chain)
			{
				char key_label[32];
				strcpy(key_label, g_HotkeySystem.GetHotkeyLabel(key).data());

				ImGui::PushID(i);
				ImGui::InputText("##keylabel", key_label, 32, ImGuiInputTextFlags_ReadOnly);
				if (ImGui::IsItemClicked())
				{
					std::erase_if(link->m_Chain, [key](int j) {
						return j == key;
					});
					g_HotkeySystem.MarkStateDirty();
					g_HotkeySystem.SaveLocalFile();
				}
				ImGui::PopID();

				i++;
				ImGui::SameLine();
			}
			ImGui::PopItemWidth();

			ImGui::SameLine();
			if (ImGui::Button("Clear"))
			{
				link->m_Chain.clear();
				g_HotkeySystem.MarkStateDirty();
				g_HotkeySystem.SaveLocalFile();
			}
		}

		ImGui::EndGroup();

		ImGui::Spacing();

		ImGui::PopID();
	}

	void DrawHotkeyBadge(std::string_view text, float spacing)
	{
		if (text.empty())
			return;

		ImGui::SameLine(0.0f, spacing);

		const char* begin = text.data();
		const char* end = text.data() + text.size();
		const ImVec2 textSize = ImGui::CalcTextSize(begin, end);
		const float padX = 6.0f;
		const float padY = 2.0f;
		const float lineHeight = ImGui::GetFrameHeight();
		const float badgeWidth = textSize.x + padX * 2.0f;
		const float badgeHeight = textSize.y + padY * 2.0f;
		const float offsetY = std::max(0.0f, (lineHeight - badgeHeight) * 0.5f);

		const ImVec2 pos = ImGui::GetCursorScreenPos();
		const ImVec2 badgeMin(pos.x, pos.y + offsetY);
		const ImVec2 badgeMax(badgeMin.x + badgeWidth, badgeMin.y + badgeHeight);

		ImGui::Dummy(ImVec2(badgeWidth, lineHeight));

		auto* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(badgeMin, badgeMax, IM_COL32(68, 68, 72, 220), 4.0f);
		drawList->AddRect(badgeMin, badgeMax, IM_COL32(100, 100, 106, 255), 4.0f, 0, 1.0f);
		drawList->AddText(ImVec2(badgeMin.x + padX, badgeMin.y + padY), IM_COL32(200, 200, 205, 255), begin, end);
	}
}