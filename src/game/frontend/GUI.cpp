#include "GUI.hpp"
#include "Menu.hpp"
#include "core/commands/BoolCommand.hpp"
#include "core/commands/Commands.hpp"
#include "core/commands/FloatCommand.hpp"
#include "core/frontend/Notifications.hpp"
#include "core/frontend/manager/UIManager.hpp"
#include "core/renderer/Renderer.hpp"
#include "core/util/Joaat.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace YimMenu
{
	static void NotifyToggle(BoolCommand* cmd)
	{
		if (!cmd)
			return;
		const bool enabled = cmd->GetState();
		Notifications::Show(cmd->GetLabel(), enabled ? "Enabled" : "Disabled",
		    enabled ? NotificationType::Success : NotificationType::Warning, 2500, nullptr, "", true);
	}

	static void AdjustFloatCommand(joaat_t id, float delta)
	{
		auto* cmd = Commands::GetCommand<FloatCommand>(id);
		if (!cmd)
			return;

		float val = std::round((cmd->GetState() + delta) * 10.0f) / 10.0f;
		if (const auto minVal = cmd->GetMinimum(); minVal.has_value())
			val = std::max(val, *minVal);
		if (const auto maxVal = cmd->GetMaximum(); maxVal.has_value())
			val = std::min(val, *maxVal);
		cmd->SetState(val);
		Notifications::Show(cmd->GetLabel(), std::format("{:.1f}x", val),
		    NotificationType::Info, 2000, nullptr, "", true);
	}
	void GUI::InitImpl()
	{
		Menu::Init();

		Renderer::AddWindowProcedureCallback([this](HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
			GUI::WndProc(hwnd, msg, wparam, lparam);
		});

		Renderer::AddRendererCallback(
		    [&] {
			    Notifications::Draw();
		    },
		    10);

		Renderer::SetSafeToRender();
	}

	void GUI::ToggleMouse()
	{
		if (!ImGui::GetCurrentContext())
			return;

		auto& io = ImGui::GetIO();
		io.MouseDrawCursor = false;
		io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
	}

	void GUI::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
	{
		if (msg == WM_KEYUP
		    && (wparam == VK_INSERT || (wparam == VK_OEM_5 && (GetKeyState(VK_CONTROL) & 0x8000) != 0)))
		{
			if (!GUI::IsOnboarding())
				Toggle();
		}
		else if (msg == WM_KEYDOWN && wparam == VK_SPACE && !(lparam & (1 << 30)))
		{
			if (!GUI::IsOnboarding() && !GUI::IsUsingKeyboard())
			{
				if (auto* cmd = Commands::GetCommand<BoolCommand>("networkghostmode"_J))
				{
					cmd->SetState(!cmd->GetState());
					NotifyToggle(cmd);
				}
			}
		}
		else if (msg == WM_KEYDOWN && !(lparam & (1 << 30))
		         && (wparam == VK_RSHIFT
		             || (wparam == VK_SHIFT && MapVirtualKeyA((static_cast<UINT>(lparam) & 0x00FF0000) >> 16, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT)))
		{
			if (!GUI::IsOnboarding() && !GUI::IsUsingKeyboard())
			{
				if (auto* cmd = Commands::GetCommand<BoolCommand>("extendedcamera"_J))
				{
					cmd->SetState(!cmd->GetState());
					NotifyToggle(cmd);
				}
			}
		}
		else if (msg == WM_KEYDOWN && wparam == 'R' && !(lparam & (1 << 30)))
		{
			if (!GUI::IsOnboarding() && !GUI::IsUsingKeyboard()
			    && (GetKeyState(VK_CONTROL) & 0x8000) == 0 && (GetKeyState(VK_MENU) & 0x8000) == 0)
			{
				if (auto* cmd = Commands::GetCommand("dmaconnect"_J))
				{
					cmd->Call();
					Notifications::Show(cmd->GetLabel(), "Reconnecting...", NotificationType::Info, 2500, nullptr, "", true);
				}
			}
		}
		else if (msg == WM_KEYDOWN && (lparam & (1 << 24)) != 0
		         && (wparam == VK_LEFT || wparam == VK_RIGHT || wparam == VK_UP || wparam == VK_DOWN))
		{
			if (!GUI::IsOnboarding() && !GUI::IsUsingKeyboard())
			{
				if (auto* camCmd = Commands::GetCommand<BoolCommand>("extendedcamera"_J); camCmd && camCmd->GetState())
				{
					if (wparam == VK_LEFT)
						AdjustFloatCommand("cameradistancemultiplier"_J, -0.1f);
					else if (wparam == VK_RIGHT)
						AdjustFloatCommand("cameradistancemultiplier"_J, 0.1f);
					else if (wparam == VK_DOWN)
						AdjustFloatCommand("cameraheightmultiplier"_J, -0.1f);
					else if (wparam == VK_UP)
						AdjustFloatCommand("cameraheightmultiplier"_J, 0.1f);
				}
			}
		}
	}

	void GUI::SetOnboardingImpl(bool state)
	{
		m_Onboarding = state;
		ToggleMouse();
	}
}
