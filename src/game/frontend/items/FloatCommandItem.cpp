#include "Items.hpp"
#include "DrawHotkey.hpp"
#include "core/commands/Command.hpp"
#include "core/commands/Commands.hpp"
#include "core/commands/FloatCommand.hpp"
#include "core/commands/HotkeySystem.hpp"
#include "core/frontend/widgets/toggle/imgui_toggle.hpp"

namespace YimMenu
{
	FloatCommandItem::FloatCommandItem(joaat_t id, std::optional<std::string> label_override, bool use_slider, std::vector<joaat_t> hotkey_ids) :
	    m_useSlider(use_slider),
	    m_Command(Commands::GetCommand<FloatCommand>(id)),
	    m_LabelOverride(std::move(label_override)),
	    m_HotkeyIds(std::move(hotkey_ids))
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
		for (const auto hotkeyId : m_HotkeyIds)
		{
			const auto badge = g_HotkeySystem.GetBadgeLabel(hotkeyId);
			if (badge.empty())
				continue;

			DrawHotkeyBadge(badge, firstBadge ? 8.0f : 4.0f);
			firstBadge = false;
		}
	}
}
