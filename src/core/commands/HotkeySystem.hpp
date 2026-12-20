#pragma once
#include "core/settings/IStateSerializer.hpp"
#include "core/util/Joaat.hpp"

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace YimMenu
{
	// TODO: this should be called something else
	struct CommandLink
	{
	public:
		std::vector<int> m_Chain{};

		CommandLink() {};
	};

	struct HotkeyBinding
	{
		joaat_t m_Id{};
		std::string m_Key{};
		std::string m_Label{};
		std::string m_Category{};
		int m_KeyCode{0};
		int m_DefaultKeyCode{0};
		bool m_AllowRepeat{false};
		std::function<void()> m_Callback{};
	};

	class HotkeySystem :
	    public IStateSerializer
	{
		std::chrono::system_clock::time_point m_LastHotkeyTriggerTime;
		bool m_BeingModified = false;
		std::vector<HotkeyBinding> m_Bindings;
		joaat_t m_ListeningId = 0;

		struct GlobalInputEvent
		{
			int vk{0};
			bool isRepeat{false};
		};

		std::atomic<bool> m_HookThreadRunning{false};
		std::atomic<bool> m_GlobalHookActive{false};
		std::atomic<DWORD> m_HookThreadId{0};
		std::thread m_HookThread;
		std::mutex m_GlobalInputMutex;
		std::deque<GlobalInputEvent> m_GlobalInputs;
		std::array<std::atomic<bool>, 256> m_MonitoredKeys{};
		std::mutex m_LocalFileMutex;
		std::filesystem::path m_LocalFilePath;

		void HookThreadMain();
		void RefreshMonitoredKeys();
		bool ProcessNormalizedInput(int vk, bool isRepeat);

	public:
		HotkeySystem();

		std::map<uint32_t, CommandLink> m_CommandHotkeys;
		void RegisterCommands();
		void RegisterDefaultBindings();

		void RegisterBinding(std::string key, std::string label, std::string category, int defaultKeyCode, bool allowRepeat, std::function<void()> callback);
		bool HandleWindowMessage(UINT msg, WPARAM wparam, LPARAM lparam);
		void StartGlobalHooks();
		void StopGlobalHooks();
		void ProcessGlobalInputs();
		bool IsGlobalHookActive() const
		{
			return m_GlobalHookActive.load();
		}

		std::vector<HotkeyBinding>& GetBindings()
		{
			return m_Bindings;
		}
		HotkeyBinding* FindBinding(joaat_t id);
		const HotkeyBinding* FindBinding(joaat_t id) const;

		int GetBindingKey(joaat_t id) const;
		void SetBindingKey(joaat_t id, int keyCode);
		void ResetBinding(joaat_t id);
		void ResetAllBindings();

		joaat_t GetListeningId() const
		{
			return m_ListeningId;
		}
		bool IsListening() const
		{
			return m_ListeningId != 0;
		}
		void StartListening(joaat_t id);
		void StopListening();

		std::string GetBadgeLabel(joaat_t id) const;
		static std::string FormatKeyName(int vk);
		static std::string FormatBadgeName(int vk);

		bool ListenAndApply(int& Hotkey, std::vector<int> blacklist = {0});
		std::string GetHotkeyLabel(int hotkey_modifiers);
		void CreateHotkey(std::vector<int>& Hotkey);

		void RunScriptImpl();
		static void RunScript();

		virtual void SaveStateImpl(nlohmann::json& state) override;
		virtual void LoadStateImpl(nlohmann::json& state) override;

		bool LoadLocalFile(const std::filesystem::path& primaryPath, const std::filesystem::path& fallbackPath = {});
		bool SaveLocalFile();
		const std::filesystem::path& GetLocalFilePath() const
		{
			return m_LocalFilePath;
		}

		static void SetBeingModifed(bool being_modified);
	};

	inline HotkeySystem g_HotkeySystem;
}
