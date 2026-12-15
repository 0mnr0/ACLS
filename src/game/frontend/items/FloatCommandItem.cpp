#include "Items.hpp"
#include "core/commands/Command.hpp"
#include "core/commands/Commands.hpp"
#include "core/commands/FloatCommand.hpp"
#include "core/frontend/widgets/toggle/imgui_toggle.hpp"

namespace YimMenu
{
	FloatCommandItem::FloatCommandItem(joaat_t id, std::optional<std::string> label_override, bool use_slider, std::vector<std::string> badges) :
	    m_useSlider(use_slider),
	    m_Command(Commands::GetCommand<FloatCommand>(id)),
	    m_LabelOverride(std::move(label_override)),
	    m_Badges(std::move(badges))
	{
	}

	void FloatCommandItem::Draw()
	{
		if (!m_Command)
		{
			ImGui::Text("Unknown!");
			return;
		}

		auto value = m_Command->GetState();
		auto label = m_LabelOverride.has_value() ? m_LabelOverride.value().c_str() : m_Command->GetLabel().c_str();
		if (!m_Command->GetMinimum().has_value() || !m_Command->GetMaximum().has_value() || !m_useSlider)
		{
			ImGui::SetNextItemWidth(150);
			if (ImGui::InputFloat(label, &value, 0.0f, 0.0f, "%.2f"))
			{
				if (m_Command->GetMinimum().has_value())
					value = std::max(value, m_Command->GetMinimum().value());
				if (m_Command->GetMaximum().has_value())
					value = std::min(value, m_Command->GetMaximum().value());
				m_Command->SetState(value);
			}
		}
		else
		{
			ImGui::SetNextItemWidth(150);
			if (ImGui::SliderFloat(label, &value, m_Command->GetMinimum().value(), m_Command->GetMaximum().value()))
			{
				m_Command->SetState(value);
			}
		}

		bool firstBadge = true;
		for (const auto& badge : m_Badges)
		{
			if (badge.empty())
				continue;

			ImGui::SameLine(0.0f, firstBadge ? 8.0f : 4.0f);
			firstBadge = false;

			const char* text       = badge.c_str();
			const ImVec2 textSize  = ImGui::CalcTextSize(text);
			const float padX       = 6.0f;
			const float padY       = 2.0f;
			const float lineHeight = ImGui::GetFrameHeight();
			const float badgeWidth = textSize.x + padX * 2.0f;
			const float badgeHeight = textSize.y + padY * 2.0f;
			const float offsetY    = std::max(0.0f, (lineHeight - badgeHeight) * 0.5f);

			const ImVec2 pos = ImGui::GetCursorScreenPos();
			const ImVec2 badgeMin(pos.x, pos.y + offsetY);
			const ImVec2 badgeMax(badgeMin.x + badgeWidth, badgeMin.y + badgeHeight);

			ImGui::Dummy(ImVec2(badgeWidth, lineHeight));

			auto* drawList = ImGui::GetWindowDrawList();
			drawList->AddRectFilled(badgeMin, badgeMax, IM_COL32(68, 68, 72, 220), 4.0f);
			drawList->AddRect(badgeMin, badgeMax, IM_COL32(100, 100, 106, 255), 4.0f, 0, 1.0f);
			drawList->AddText(ImVec2(badgeMin.x + padX, badgeMin.y + padY), IM_COL32(200, 200, 205, 255), text);
		}
	}
}