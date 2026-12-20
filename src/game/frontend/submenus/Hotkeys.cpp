#include "Hotkeys.hpp"
#include "core/commands/HotkeySystem.hpp"
#include "game/frontend/items/Items.hpp"

#include <string>
#include <vector>

namespace YimMenu::Submenus
{
	Hotkeys::Hotkeys() :
	    #define ICON_FA_KEYBOARD "\xef\x84\x9c"
	    Submenu::Submenu("Hotkeys", ICON_FA_KEYBOARD)
	{
		auto main = std::make_shared<Category>("Main");
		auto bindingsGroup = std::make_shared<Group>("Hotkeys", -1);

		bindingsGroup->AddItem(std::make_shared<ImGuiItem>([] {
			ImGui::TextDisabled("Click a binding to assign a new key. Press Esc to cancel.");
			ImGui::Spacing();

			auto& bindings = g_HotkeySystem.GetBindings();

			// Collect unique categories in registration order
			std::vector<std::string> categories;
			for (const auto& binding : bindings)
			{
				if (std::find(categories.begin(), categories.end(), binding.m_Category) == categories.end())
					categories.push_back(binding.m_Category);
			}

			for (const auto& category : categories)
			{
				ImGui::Spacing();
				ImGui::TextColored(ImVec4(0.51f, 0.90f, 0.65f, 1.0f), "%s", category.c_str());
				ImGui::Separator();
				ImGui::Spacing();

				const std::string tableId = "##HotkeysTable_" + category;
				if (ImGui::BeginTable(tableId.c_str(), 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
				{
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch);
					ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, 130.0f);
					ImGui::TableSetupColumn("Clear", ImGuiTableColumnFlags_WidthFixed, 60.0f);
					ImGui::TableSetupColumn("Reset", ImGuiTableColumnFlags_WidthFixed, 60.0f);

					for (auto& binding : bindings)
					{
						if (binding.m_Category != category)
							continue;

						ImGui::TableNextRow();
						ImGui::PushID(static_cast<int>(binding.m_Id));

						// Action label
						ImGui::TableSetColumnIndex(0);
						ImGui::AlignTextToFramePadding();
						ImGui::TextUnformatted(binding.m_Label.c_str());

						// Keybind button
						ImGui::TableSetColumnIndex(1);
						const bool isListening = (g_HotkeySystem.GetListeningId() == binding.m_Id);
						const bool isUnbound = (binding.m_KeyCode == 0);
						std::string btnLabel = isListening ? "Press a key..." : HotkeySystem::FormatKeyName(binding.m_KeyCode);

						if (isListening)
						{
							ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.35f, 0.59f, 0.35f, 1.0f));
							ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.42f, 0.68f, 0.42f, 1.0f));
							ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.47f, 0.75f, 0.47f, 1.0f));
						}
						else
						{
							ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.19f, 0.21f, 1.0f));
							ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.25f, 0.27f, 0.30f, 1.0f));
							ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.30f, 0.32f, 0.36f, 1.0f));
						}

						if (isUnbound && !isListening)
							ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.55f, 0.58f, 1.0f));

						if (ImGui::Button((btnLabel + "##bind").c_str(), ImVec2(-FLT_MIN, 0.0f)))
						{
							if (isListening)
								g_HotkeySystem.StopListening();
							else
								g_HotkeySystem.StartListening(binding.m_Id);
						}

						if (isUnbound && !isListening)
							ImGui::PopStyleColor();
						ImGui::PopStyleColor(3);

						if (ImGui::IsItemHovered())
						{
							if (isListening)
								ImGui::SetTooltip("Press any key or mouse button to bind, or Esc to cancel.");
							else
								ImGui::SetTooltip("Default: %s", HotkeySystem::FormatKeyName(binding.m_DefaultKeyCode).c_str());
						}

						// Clear button
						ImGui::TableSetColumnIndex(2);
						ImGui::BeginDisabled(isUnbound);
						if (ImGui::Button("Clear", ImVec2(-FLT_MIN, 0.0f)))
						{
							if (isListening)
								g_HotkeySystem.StopListening();
							g_HotkeySystem.SetBindingKey(binding.m_Id, 0);
						}
						ImGui::EndDisabled();

						// Reset button
						ImGui::TableSetColumnIndex(3);
						ImGui::BeginDisabled(binding.m_KeyCode == binding.m_DefaultKeyCode);
						if (ImGui::Button("Reset", ImVec2(-FLT_MIN, 0.0f)))
						{
							if (isListening)
								g_HotkeySystem.StopListening();
							g_HotkeySystem.ResetBinding(binding.m_Id);
						}
						ImGui::EndDisabled();

						ImGui::PopID();
					}

					ImGui::EndTable();
				}
			}

			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();

			if (ImGui::Button("Reset All to Defaults"))
			{
				g_HotkeySystem.StopListening();
				g_HotkeySystem.ResetAllBindings();
			}

			if (const auto& localPath = g_HotkeySystem.GetLocalFilePath(); !localPath.empty())
			{
				const auto pathUtf8 = localPath.u8string();
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("Saved locally: %s", reinterpret_cast<const char*>(pathUtf8.c_str()));
			}
		}));

		main->AddItem(std::move(bindingsGroup));
		AddCategory(std::move(main));
	}
}
