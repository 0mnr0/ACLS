#include "HotkeySystem.hpp"
#include "BoolCommand.hpp"
#include "Commands.hpp"
#include "FloatCommand.hpp"
#include "LoopedCommand.hpp"
#include "core/backend/FiberPool.hpp"
#include "core/backend/ScriptMgr.hpp"
#include "core/frontend/Notifications.hpp"
#include "core/renderer/Renderer.hpp"
#include "core/util/Joaat.hpp"
#include "game/frontend/GUI.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace YimMenu
{
	namespace
	{
		void NotifyToggle(BoolCommand* cmd)
		{
			if (!cmd)
				return;
			const bool enabled = cmd->GetState();
			Notifications::Show(cmd->GetLabel(), enabled ? "Enabled" : "Disabled",
			    enabled ? NotificationType::Success : NotificationType::Warning, 2500, nullptr, "", true);
		}

		void AdjustFloatCommand(joaat_t id, float delta)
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

		bool IsCtrlOrAltKey(int vk)
		{
			return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL
			    || vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
		}

		bool IsExtendedNavigationKey(int vk)
		{
			switch (vk)
			{
			case VK_LEFT:
			case VK_RIGHT:
			case VK_UP:
			case VK_DOWN:
			case VK_HOME:
			case VK_END:
			case VK_PRIOR:
			case VK_NEXT:
			case VK_INSERT:
			case VK_DELETE:
				return true;
			default:
				return false;
			}
		}

		bool NormalizeInputMessage(UINT msg, WPARAM wparam, LPARAM lparam, int& outVk, bool& outIsRepeat)
		{
			outVk = 0;
			outIsRepeat = false;

			if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)
			{
				outIsRepeat = (lparam & (1 << 30)) != 0;
				const bool isExtended = (lparam & (1 << 24)) != 0;
				int vk = static_cast<int>(wparam);

				if (vk == VK_SHIFT)
				{
					const UINT scanCode = (static_cast<UINT>(lparam) & 0x00FF0000) >> 16;
					const UINT mapped = MapVirtualKeyA(scanCode, MAPVK_VSC_TO_VK_EX);
					vk = (mapped == VK_RSHIFT) ? VK_RSHIFT : VK_LSHIFT;
				}
				else if (vk == VK_CONTROL)
				{
					vk = isExtended ? VK_RCONTROL : VK_LCONTROL;
				}
				else if (vk == VK_MENU)
				{
					vk = isExtended ? VK_RMENU : VK_LMENU;
				}
				else if (IsExtendedNavigationKey(vk) && !isExtended)
				{
					// Ignore numpad navigation keys when NumLock is off
					return false;
				}

				outVk = vk;
				return outVk != 0;
			}

			if (msg == WM_MBUTTONDOWN)
			{
				outVk = VK_MBUTTON;
				return true;
			}

			if (msg == WM_XBUTTONDOWN)
			{
				outVk = (GET_XBUTTON_WPARAM(wparam) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
				return true;
			}

			return false;
		}
		struct PollKeyState
		{
			bool wasMonitored{false};
			bool wasDown{false};
			std::chrono::steady_clock::time_point pressedAt{};
			std::chrono::steady_clock::time_point lastRepeatAt{};
		};
	}

	HotkeySystem::HotkeySystem() :
	    IStateSerializer("hotkeys")
	{
		for (auto& flag : m_MonitoredKeys)
			flag.store(false, std::memory_order_relaxed);
	}

	void HotkeySystem::RefreshMonitoredKeys()
	{
		std::array<bool, 256> active{};
		for (const auto& binding : m_Bindings)
		{
			if (binding.m_KeyCode > 0 && binding.m_KeyCode < 256)
				active[binding.m_KeyCode] = true;
		}
		for (std::size_t i = 0; i < 256; ++i)
			m_MonitoredKeys[i].store(active[i], std::memory_order_relaxed);
	}

	void HotkeySystem::StartGlobalHooks()
	{
		if (m_HookThreadRunning.exchange(true))
			return;

		RefreshMonitoredKeys();
		m_HookThread = std::thread(&HotkeySystem::HookThreadMain, this);
	}

	void HotkeySystem::StopGlobalHooks()
	{
		if (!m_HookThreadRunning.exchange(false))
			return;

		if (m_HookThread.joinable())
			m_HookThread.join();

		m_GlobalHookActive.store(false);
		m_HookThreadId.store(0);
	}

	void HotkeySystem::HookThreadMain()
	{
		m_HookThreadId.store(GetCurrentThreadId());

		std::array<PollKeyState, 256> states{};
		// Snapshot initial physical key state so keys already held at startup don't false-trigger
		for (int vk = 1; vk < 256; ++vk)
		{
			if (m_MonitoredKeys[vk].load(std::memory_order_relaxed))
			{
				states[vk].wasMonitored = true;
				states[vk].wasDown = (GetAsyncKeyState(vk) & 0x8000) != 0;
			}
		}

		m_GlobalHookActive.store(true);
		LOG(INFO) << "Global hotkey polling active (works when unfocused)";

		constexpr auto k_RepeatInitialDelay = std::chrono::milliseconds(350);
		constexpr auto k_RepeatInterval = std::chrono::milliseconds(65);

		while (m_HookThreadRunning.load())
		{
			const auto now = std::chrono::steady_clock::now();

			for (int vk = 1; vk < 256; ++vk)
			{
				auto& st = states[vk];
				if (!m_MonitoredKeys[vk].load(std::memory_order_relaxed))
				{
					st.wasMonitored = false;
					st.wasDown = false;
					continue;
				}

				const bool isDown = (GetAsyncKeyState(vk) & 0x8000) != 0;
				if (!st.wasMonitored)
				{
					// Newly bound key: wait for release before triggering
					st.wasMonitored = true;
					st.wasDown = isDown;
					st.pressedAt = now;
					st.lastRepeatAt = now;
					continue;
				}

				if (isDown && !st.wasDown)
				{
					st.wasDown = true;
					st.pressedAt = now;
					st.lastRepeatAt = now;
					std::lock_guard lock(m_GlobalInputMutex);
					m_GlobalInputs.push_back({vk, false});
				}
				else if (isDown && st.wasDown)
				{
					if (now - st.pressedAt >= k_RepeatInitialDelay && now - st.lastRepeatAt >= k_RepeatInterval)
					{
						st.lastRepeatAt = now;
						std::lock_guard lock(m_GlobalInputMutex);
						m_GlobalInputs.push_back({vk, true});
					}
				}
				else if (!isDown && st.wasDown)
				{
					st.wasDown = false;
				}
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}

		m_GlobalHookActive.store(false);
	}

	void HotkeySystem::ProcessGlobalInputs()
	{
		std::deque<GlobalInputEvent> events;
		{
			std::lock_guard lock(m_GlobalInputMutex);
			events.swap(m_GlobalInputs);
		}

		if (m_ListeningId != 0)
			return;

		for (const auto& ev : events)
			ProcessNormalizedInput(ev.vk, ev.isRepeat);
	}

	void HotkeySystem::RegisterCommands()
	{
		auto& cmds = Commands::GetCommands();

		for (auto& [hash, cmd] : cmds)
		{
			CommandLink link;
			m_CommandHotkeys.insert(std::make_pair(hash, link));
		}

		RegisterDefaultBindings();
	}

	void HotkeySystem::RegisterDefaultBindings()
	{
		if (!m_Bindings.empty())
			return;

		RegisterBinding("dmaconnect", "Connect / Reconnect", "DMA", 'R', false, [] {
			if (auto* cmd = Commands::GetCommand("dmaconnect"_J))
			{
				cmd->Call();
				Notifications::Show(cmd->GetLabel(), "Reconnecting...", NotificationType::Info, 2500, nullptr, "", true);
			}
		});

		RegisterBinding("networkghostmode", "Network Ghost Mode", "Vehicle", VK_SPACE, false, [] {
			if (auto* cmd = Commands::GetCommand<BoolCommand>("networkghostmode"_J))
			{
				cmd->SetState(!cmd->GetState());
				NotifyToggle(cmd);
			}
		});

		RegisterBinding("extendedcamera", "Camera Distance Multiplier", "Other", VK_RSHIFT, false, [] {
			if (auto* cmd = Commands::GetCommand<BoolCommand>("extendedcamera"_J))
			{
				cmd->SetState(!cmd->GetState());
				NotifyToggle(cmd);
			}
		});

		RegisterBinding("cameradistancedec", "Camera Distance -", "Other", VK_LEFT, true, [] {
			if (auto* camCmd = Commands::GetCommand<BoolCommand>("extendedcamera"_J); camCmd && camCmd->GetState())
				AdjustFloatCommand("cameradistancemultiplier"_J, -0.1f);
		});

		RegisterBinding("cameradistanceinc", "Camera Distance +", "Other", VK_RIGHT, true, [] {
			if (auto* camCmd = Commands::GetCommand<BoolCommand>("extendedcamera"_J); camCmd && camCmd->GetState())
				AdjustFloatCommand("cameradistancemultiplier"_J, 0.1f);
		});

		RegisterBinding("cameraheightinc", "Camera Height +", "Other", VK_UP, true, [] {
			if (auto* camCmd = Commands::GetCommand<BoolCommand>("extendedcamera"_J); camCmd && camCmd->GetState())
				AdjustFloatCommand("cameraheightmultiplier"_J, 0.1f);
		});

		RegisterBinding("cameraheightdec", "Camera Height -", "Other", VK_DOWN, true, [] {
			if (auto* camCmd = Commands::GetCommand<BoolCommand>("extendedcamera"_J); camCmd && camCmd->GetState())
				AdjustFloatCommand("cameraheightmultiplier"_J, -0.1f);
		});
	}

	void HotkeySystem::RegisterBinding(std::string key, std::string label, std::string category, int defaultKeyCode, bool allowRepeat, std::function<void()> callback)
	{
		const joaat_t id = Joaat(key);
		if (auto* existing = FindBinding(id))
		{
			existing->m_Label = std::move(label);
			existing->m_Category = std::move(category);
			existing->m_DefaultKeyCode = defaultKeyCode;
			existing->m_AllowRepeat = allowRepeat;
			existing->m_Callback = std::move(callback);
			return;
		}

		HotkeyBinding binding{};
		binding.m_Id = id;
		binding.m_Key = std::move(key);
		binding.m_Label = std::move(label);
		binding.m_Category = std::move(category);
		binding.m_KeyCode = defaultKeyCode;
		binding.m_DefaultKeyCode = defaultKeyCode;
		binding.m_AllowRepeat = allowRepeat;
		binding.m_Callback = std::move(callback);
		m_Bindings.push_back(std::move(binding));
		RefreshMonitoredKeys();
	}

	bool HotkeySystem::HandleWindowMessage(UINT msg, WPARAM wparam, LPARAM lparam)
	{
		// When global polling is active and we are not rebinding a hotkey, skip WndProc to avoid double-triggering
		if (m_GlobalHookActive.load() && m_ListeningId == 0)
			return false;

		int vk = 0;
		bool isRepeat = false;
		if (!NormalizeInputMessage(msg, wparam, lparam, vk, isRepeat))
			return false;

		return ProcessNormalizedInput(vk, isRepeat);
	}

	bool HotkeySystem::ProcessNormalizedInput(int vk, bool isRepeat)
	{
		const bool isAppForeground = (GetForegroundWindow() == Renderer::GetWindow());

		if (m_ListeningId != 0)
		{
			if (!isAppForeground)
				return false;

			if (isRepeat)
				return true;

			if (vk == VK_ESCAPE)
			{
				StopListening();
				return true;
			}

			SetBindingKey(m_ListeningId, vk);
			StopListening();
			return true;
		}

		if (GUI::IsOnboarding() || m_BeingModified)
			return false;

		// Do not fire hotkeys while typing inside our own app's text fields
		if (isAppForeground && GUI::IsUsingKeyboard())
			return false;

		const bool ctrlHeld = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
		const bool altHeld = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;

		bool handled = false;
		for (auto& binding : m_Bindings)
		{
			if (binding.m_KeyCode == 0 || binding.m_KeyCode != vk)
				continue;

			if (isRepeat && !binding.m_AllowRepeat)
				continue;

			if (!IsCtrlOrAltKey(vk) && (ctrlHeld || altHeld))
				continue;

			if (binding.m_Callback)
				binding.m_Callback();
			handled = true;
		}

		return handled;
	}

	HotkeyBinding* HotkeySystem::FindBinding(joaat_t id)
	{
		for (auto& binding : m_Bindings)
			if (binding.m_Id == id)
				return &binding;
		return nullptr;
	}

	const HotkeyBinding* HotkeySystem::FindBinding(joaat_t id) const
	{
		for (const auto& binding : m_Bindings)
			if (binding.m_Id == id)
				return &binding;
		return nullptr;
	}

	int HotkeySystem::GetBindingKey(joaat_t id) const
	{
		if (const auto* binding = FindBinding(id))
			return binding->m_KeyCode;
		return 0;
	}

	void HotkeySystem::SetBindingKey(joaat_t id, int keyCode)
	{
		if (auto* binding = FindBinding(id))
		{
			if (binding->m_KeyCode != keyCode)
			{
				binding->m_KeyCode = keyCode;
				RefreshMonitoredKeys();
				MarkStateDirty();
				SaveLocalFile();
			}
		}
	}

	void HotkeySystem::ResetBinding(joaat_t id)
	{
		if (auto* binding = FindBinding(id))
			SetBindingKey(id, binding->m_DefaultKeyCode);
	}

	void HotkeySystem::ResetAllBindings()
	{
		bool changed = false;
		for (auto& binding : m_Bindings)
		{
			if (binding.m_KeyCode != binding.m_DefaultKeyCode)
			{
				binding.m_KeyCode = binding.m_DefaultKeyCode;
				changed = true;
			}
		}
		if (changed)
		{
			RefreshMonitoredKeys();
			MarkStateDirty();
			SaveLocalFile();
		}
	}

	void HotkeySystem::StartListening(joaat_t id)
	{
		m_ListeningId = id;
		m_BeingModified = (id != 0);
	}

	void HotkeySystem::StopListening()
	{
		m_ListeningId = 0;
		m_BeingModified = false;
	}

	std::string HotkeySystem::GetBadgeLabel(joaat_t id) const
	{
		const int vk = GetBindingKey(id);
		if (vk == 0)
			return {};
		return FormatBadgeName(vk);
	}

	std::string HotkeySystem::FormatBadgeName(int vk)
	{
		if (vk == 0)
			return {};

		switch (vk)
		{
		case VK_SPACE: return "SPACE";
		case VK_LSHIFT: return "LShift";
		case VK_RSHIFT: return "RShift";
		case VK_SHIFT: return "Shift";
		case VK_LCONTROL: return "LCtrl";
		case VK_RCONTROL: return "RCtrl";
		case VK_CONTROL: return "Ctrl";
		case VK_LMENU: return "LAlt";
		case VK_RMENU: return "RAlt";
		case VK_MENU: return "Alt";
		case VK_LEFT: return "\xE2\x86\x90";
		case VK_UP: return "\xE2\x86\x91";
		case VK_RIGHT: return "\xE2\x86\x92";
		case VK_DOWN: return "\xE2\x86\x93";
		case VK_BACK: return "Backspace";
		case VK_TAB: return "Tab";
		case VK_RETURN: return "Enter";
		case VK_CAPITAL: return "Caps";
		case VK_INSERT: return "Ins";
		case VK_DELETE: return "Del";
		case VK_HOME: return "Home";
		case VK_END: return "End";
		case VK_PRIOR: return "PgUp";
		case VK_NEXT: return "PgDn";
		case VK_MBUTTON: return "Mouse3";
		case VK_XBUTTON1: return "Mouse4";
		case VK_XBUTTON2: return "Mouse5";
		case VK_OEM_3: return "~";
		case VK_OEM_MINUS: return "-";
		case VK_OEM_PLUS: return "=";
		case VK_OEM_4: return "[";
		case VK_OEM_6: return "]";
		case VK_OEM_5: return "\\";
		case VK_OEM_1: return ";";
		case VK_OEM_7: return "'";
		case VK_OEM_COMMA: return ",";
		case VK_OEM_PERIOD: return ".";
		case VK_OEM_2: return "/";
		default: break;
		}

		if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z'))
			return std::string(1, static_cast<char>(vk));

		if (vk >= VK_F1 && vk <= VK_F24)
			return std::format("F{}", vk - VK_F1 + 1);

		if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
			return std::format("Num {}", vk - VK_NUMPAD0);

		UINT scanCode = MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
		if (scanCode != 0)
		{
			LONG lParam = static_cast<LONG>(scanCode << 16);
			if (IsExtendedNavigationKey(vk))
				lParam |= (1 << 24);

			char keyName[32]{};
			if (GetKeyNameTextA(lParam, keyName, static_cast<int>(sizeof(keyName))) > 0)
				return keyName;
		}

		return std::format("Key {}", vk);
	}

	std::string HotkeySystem::FormatKeyName(int vk)
	{
		if (vk == 0)
			return "Unbound";
		return FormatBadgeName(vk);
	}

	bool HotkeySystem::ListenAndApply(int& Hotkey, std::vector<int> Blacklist)
	{
		static auto IsKeyBlacklisted = [Blacklist](int Key) -> bool {
			for (auto Key_ : Blacklist)
				if (Key_ == Key)
					return true;

			return false;
		};

		for (int i = 0; i < VK_OEM_CLEAR; i++)
		{
			if ((GetKeyState(i) & 0x8000) && i != 1 && !IsKeyBlacklisted(i))
			{
				Hotkey = i;
				return true;
			}
		}

		return false;
	}

	std::string HotkeySystem::GetHotkeyLabel(int HotkeyModifier)
	{
		return FormatBadgeName(HotkeyModifier);
	}

	void HotkeySystem::CreateHotkey(std::vector<int>& chain)
	{
		static auto is_key_unique = [this](int Key, std::vector<int> List) -> bool {
			for (auto& _key : List)
				if (_key == Key)
					return false;

			return true;
		};

		int pressed_key = 0;
		if (ListenAndApply(pressed_key, chain))
		{
			MarkStateDirty();

			if (is_key_unique(pressed_key, chain))
			{
				chain.push_back(pressed_key);
			}
			SaveLocalFile();
		}
	}

	void HotkeySystem::RunScriptImpl()
	{
		while (g_Running)
		{
			const bool typingInApp = (GetForegroundWindow() == Renderer::GetWindow() && GUI::IsUsingKeyboard());
			if (!m_BeingModified && Renderer::IsInitialized() && !typingInApp)
			{
				for (auto& [hash, link] : m_CommandHotkeys)
				{
					if (link.m_Chain.empty())
						continue;

					bool all_keys_pressed = true;

					for (auto modifier : link.m_Chain)
					{
						if (!(GetAsyncKeyState(modifier) & 0x8000))
						{
							all_keys_pressed = false;
						}
					}

					if (all_keys_pressed && std::chrono::system_clock::now() - m_LastHotkeyTriggerTime > 100ms)
					{
						auto command = Commands::GetCommand(hash);
						if (command)
						{
							command->Call();
							if (auto* boolCmd = dynamic_cast<BoolCommand*>(command))
							{
								const bool enabled = boolCmd->GetState();
								Notifications::Show(command->GetLabel(), enabled ? "Enabled" : "Disabled",
								    enabled ? NotificationType::Success : NotificationType::Warning, 2500, nullptr, "", true);
							}
							else
							{
								Notifications::Show(command->GetLabel(), "Triggered", NotificationType::Info, 2500, nullptr, "", true);
							}
						}
						m_LastHotkeyTriggerTime = std::chrono::system_clock::now();
					}
				}
			}
			ScriptMgr::Yield();
		}
	}

	void HotkeySystem::RunScript()
	{
		g_HotkeySystem.RunScriptImpl();
	}

	void HotkeySystem::SaveStateImpl(nlohmann::json& state)
	{
		for (const auto& hotkey : m_CommandHotkeys)
		{
			std::string key = std::to_string(hotkey.first);

			if (!hotkey.second.m_Chain.empty())
			{
				state[key] = hotkey.second.m_Chain;
			}
			else if (state.contains(key))
			{
				state.erase(key);
			}
		}

		nlohmann::json bindingsJson = nlohmann::json::object();
		for (const auto& binding : m_Bindings)
		{
			bindingsJson[binding.m_Key] = binding.m_KeyCode;
		}
		state["bindings"] = std::move(bindingsJson);
	}

	void HotkeySystem::LoadStateImpl(nlohmann::json& state)
	{
		for (auto& [key, value] : state.items())
		{
			if (key == "bindings")
			{
				if (value.is_object())
				{
					for (auto& [bindKey, bindVal] : value.items())
					{
						if (!bindVal.is_number_integer())
							continue;
						if (auto* binding = FindBinding(Joaat(bindKey)))
							binding->m_KeyCode = bindVal.get<int>();
					}
					RefreshMonitoredKeys();
				}
				continue;
			}

			try
			{
				const uint32_t hash = static_cast<uint32_t>(std::stoul(key));
				if (m_CommandHotkeys.contains(hash) && value.is_array())
					m_CommandHotkeys[hash].m_Chain = value.get<std::vector<int>>();
			}
			catch (...)
			{
			}
		}
	}

	bool HotkeySystem::LoadLocalFile(const std::filesystem::path& primaryPath, const std::filesystem::path& fallbackPath)
	{
		const auto normalizedPrimary = primaryPath.empty() ? std::filesystem::path{} : primaryPath.lexically_normal();
		const auto normalizedFallback = fallbackPath.empty() ? std::filesystem::path{} : fallbackPath.lexically_normal();

		auto tryLoadFrom = [this](const std::filesystem::path& path) -> bool {
			if (path.empty())
				return false;

			std::error_code ec;
			if (!std::filesystem::exists(path, ec) || ec)
				return false;

			try
			{
				std::ifstream file(path, std::ios::in | std::ios::binary);
				if (!file.is_open())
				{
					LOG(WARNING) << "Failed to open local hotkeys file for reading: " << path.string();
					return false;
				}

				nlohmann::json data;
				file >> data;
				if (!data.is_object())
				{
					LOG(WARNING) << "Invalid JSON root in local hotkeys file: " << path.string();
					return false;
				}

				for (auto& [hash, link] : m_CommandHotkeys)
					link.m_Chain.clear();

				LoadStateImpl(data);
				return true;
			}
			catch (const std::exception& e)
			{
				LOG(WARNING) << "Failed to load local hotkeys file (" << path.string() << "): " << e.what();
				return false;
			}
		};

		if (!normalizedPrimary.empty() && tryLoadFrom(normalizedPrimary))
		{
			{
				std::lock_guard lock(m_LocalFileMutex);
				m_LocalFilePath = normalizedPrimary;
			}
			LOG(INFO) << "Loaded local hotkeys from: " << normalizedPrimary.string();
			return true;
		}

		// If primary file doesn't exist yet (or is unreadable), try migrating from fallback file
		const bool loadedFallback = (!normalizedFallback.empty() && normalizedFallback != normalizedPrimary && tryLoadFrom(normalizedFallback));
		if (loadedFallback)
			LOG(INFO) << "Loaded hotkeys from fallback file: " << normalizedFallback.string();

		if (!normalizedPrimary.empty())
		{
			{
				std::lock_guard lock(m_LocalFileMutex);
				m_LocalFilePath = normalizedPrimary;
			}
			if (SaveLocalFile())
			{
				LOG(INFO) << "Saved local hotkeys file to: " << normalizedPrimary.string();
				return true;
			}
		}

		if (!normalizedFallback.empty() && normalizedFallback != normalizedPrimary)
		{
			{
				std::lock_guard lock(m_LocalFileMutex);
				m_LocalFilePath = normalizedFallback;
			}
			if (loadedFallback || SaveLocalFile())
			{
				LOG(INFO) << "Using fallback local hotkeys file: " << normalizedFallback.string();
				return true;
			}
		}

		return false;
	}

	bool HotkeySystem::SaveLocalFile()
	{
		std::lock_guard lock(m_LocalFileMutex);

		if (m_LocalFilePath.empty())
			return false;

		try
		{
			if (m_LocalFilePath.has_parent_path())
			{
				std::error_code ec;
				std::filesystem::create_directories(m_LocalFilePath.parent_path(), ec);
			}

			nlohmann::json data = nlohmann::json::object();
			SaveStateImpl(data);
			const std::string payload = data.dump(4);

			std::filesystem::path tmpPath = m_LocalFilePath;
			tmpPath += L".tmp";

			{
				std::ofstream file(tmpPath, std::ios::out | std::ios::trunc | std::ios::binary);
				if (!file.is_open())
				{
					LOG(WARNING) << "Failed to open temp hotkeys file for writing: " << tmpPath.string();
					return false;
				}

				file.write(payload.data(), static_cast<std::streamsize>(payload.size()));
				file.flush();
				if (!file.good())
				{
					LOG(WARNING) << "Failed while writing temp hotkeys file: " << tmpPath.string();
					file.close();
					std::error_code rmEc;
					std::filesystem::remove(tmpPath, rmEc);
					return false;
				}
			}

			if (!MoveFileExW(tmpPath.c_str(), m_LocalFilePath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
			{
				std::error_code rmEc;
				std::filesystem::remove(tmpPath, rmEc);

				// Fallback to direct write if atomic replace failed (e.g. antivirus/filesystem lock)
				std::ofstream directFile(m_LocalFilePath, std::ios::out | std::ios::trunc | std::ios::binary);
				if (!directFile.is_open())
				{
					LOG(WARNING) << "Failed to save local hotkeys file: " << m_LocalFilePath.string();
					return false;
				}
				directFile.write(payload.data(), static_cast<std::streamsize>(payload.size()));
				directFile.flush();
				if (!directFile.good())
				{
					LOG(WARNING) << "Failed while writing local hotkeys file: " << m_LocalFilePath.string();
					return false;
				}
			}

			return true;
		}
		catch (const std::exception& e)
		{
			LOG(WARNING) << "Failed to save local hotkeys file (" << m_LocalFilePath.string() << "): " << e.what();
			return false;
		}
	}

	void HotkeySystem::SetBeingModifed(bool being_modified)
	{
		g_HotkeySystem.m_BeingModified = being_modified;
	}
}
