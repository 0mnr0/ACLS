#include "Items.hpp"
#include "core/commands/Commands.hpp"
#include "core/commands/Command.hpp"
#include "core/commands/HotkeySystem.hpp"
#include "core/backend/FiberPool.hpp"
#include "DrawHotkey.hpp"

namespace YimMenu
{
	CommandItem::CommandItem(joaat_t id, std::optional<std::string> label_override, std::optional<std::string> badge) :
	    m_Command(Commands::GetCommand<Command>(id)),
	    m_LabelOverride(std::move(label_override)),
	    m_Badge(std::move(badge))
	{
	}

	void CommandItem::Draw()
	{
		if (!m_Command)
		{
			ImGui::Text("Unknown!");
			return;
		}

		if (ImGui::Button(m_LabelOverride.has_value() ? m_LabelOverride.value().data() : m_Command->GetLabel().data()))
		{
			// Capture the command by value, not 'this'. This item may be drawn from a 
			// Lua command handle's :draw()) and gets destroyed before the FiberPool task runs.
			auto command = m_Command;
			FiberPool::Push([command] {
				command->Call();
			});
		}

		// TODO: refactor this

		auto windowLabel = std::format("{} Hotkey", m_Command->GetLabel());

		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("%s", m_Command->GetDescription().data());
			if (GetAsyncKeyState(VK_CAPITAL) & 0x8000)
				ImGui::OpenPopup(std::format("{} Hotkey", m_Command->GetLabel()).data());
		}

		if (m_Badge.has_value() && !m_Badge->empty())
		{
			ImGui::SameLine(0.0f, 8.0f);

			const char* text = m_Badge->c_str();
			const ImVec2 textSize = ImGui::CalcTextSize(text);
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
			drawList->AddText(ImVec2(badgeMin.x + padX, badgeMin.y + padY), IM_COL32(200, 200, 205, 255), text);
		}

		ImGui::SetNextWindowSize(ImVec2(500, 120));
		if (ImGui::BeginPopupModal(windowLabel.data(), nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar))
		{
			ImGui::BulletText("Enter a keystroke");

			ImGui::Separator();

			HotkeySystem::SetBeingModifed(true);

			if (auto it = g_HotkeySystem.m_CommandHotkeys.find(m_Command->GetHash()); it != g_HotkeySystem.m_CommandHotkeys.end())
				DrawHotkey(&it->second, m_Command->GetLabel());

			ImGui::Spacing();
			if (ImGui::Button("Close") || ((!ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered()) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))
			{
				HotkeySystem::SetBeingModifed(false);
				ImGui::CloseCurrentPopup();
			}

			ImGui::EndPopup();
		}
	}
}