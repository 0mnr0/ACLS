#include "Items.hpp"
#include "core/commands/Commands.hpp"
#include "core/commands/Command.hpp"
#include "core/commands/LoopedCommand.hpp"
#include "core/frontend/widgets/toggle/imgui_toggle.hpp"

namespace YimMenu
{
	BoolCommandItem::BoolCommandItem(joaat_t id, std::optional<std::string> label_override, std::optional<std::string> badge) :
	    m_Command(Commands::GetCommand<BoolCommand>(id)),
	    m_LabelOverride(std::move(label_override)),
	    m_Badge(std::move(badge))
	{
	}

	void BoolCommandItem::Draw()
	{
		if (!m_Command)
		{
			ImGui::Text("Unknown!");
			return;
		}

		bool enabled = m_Command->GetState();
		if (ImGui::Toggle(m_LabelOverride.has_value() ? m_LabelOverride.value().data() : m_Command->GetLabel().data(), &enabled))
			m_Command->SetState(enabled);

		// TODO: refactor this

		auto windowLabel = std::format("{} Hotkey", m_Command->GetLabel());

		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("%s", m_Command->GetDescription().data());
			if (GetAsyncKeyState(VK_OEM_3) & 0x8000)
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
			ImGui::BulletText("Hover over the command name to change its hotkey");
			ImGui::BulletText("Press any registered key to remove");
			ImGui::Separator();


			ImGui::Spacing();
			if (ImGui::Button("Close") || ((!ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered()) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))
				ImGui::CloseCurrentPopup();

			ImGui::EndPopup();
		}
	}
}