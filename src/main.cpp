#include "common.hpp"
#include "core/commands/BoolCommand.hpp"
#include "core/commands/Commands.hpp"
#include "core/commands/HotkeySystem.hpp"
#include "core/dma/DmaMemory.hpp"
#include "core/dma/IMemory.hpp"
#include "core/filemgr/FileMgr.hpp"
#include "core/frontend/Notifications.hpp"
#include "core/logger/LogHelper.hpp"
#include "core/renderer/Renderer.hpp"
#include "core/settings/Settings.hpp"
#include "game/backend/DmaSession.hpp"
#include "game/backend/RemoteControl.hpp"
#include "game/frontend/GUI.hpp"

namespace
{
	std::filesystem::path GetExecutableDirectory()
	{
		std::wstring buf(MAX_PATH, L'\0');
		for (;;)
		{
			const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
			if (len == 0)
				return std::filesystem::current_path();
			if (len < buf.size())
			{
				buf.resize(len);
				return std::filesystem::path(buf).parent_path();
			}
			buf.resize(buf.size() * 2);
		}
	}

	std::filesystem::path GetAppDataDirectory()
	{
		if (const wchar_t* appdataEnv = _wgetenv(L"APPDATA"); appdataEnv && *appdataEnv)
			return std::filesystem::path(appdataEnv);
		return GetExecutableDirectory();
	}

	std::atomic<bool> g_ShutdownDone{false};

	BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType)
	{
		switch (ctrlType)
		{
		case CTRL_C_EVENT:
		case CTRL_BREAK_EVENT:
		case CTRL_CLOSE_EVENT:
		case CTRL_LOGOFF_EVENT:
		case CTRL_SHUTDOWN_EVENT:
			YimMenu::g_Running = false;
			YimMenu::Renderer::CloseWindow();
			for (int i = 0; i < 400 && !g_ShutdownDone.load(); ++i)
				Sleep(10);
			return TRUE;
		default:
			return FALSE;
		}
	}
}

int main()
{
	using namespace YimMenu;

	const auto exeDir = GetExecutableDirectory();
	const auto appdata = GetAppDataDirectory();

	FileMgr::Init(appdata / "SafeYimV2_DMA");
	LogHelper::Init("SafeYimV2 DMA", FileMgr::GetProjectFile("./cout.log"));
	SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

	LOG(INFO) << "Starting SafeYimV2 DMA...";

	g_Memory = std::make_unique<DmaMemory>();
	g_HotkeySystem.RegisterCommands();
	Settings::Initialize(FileMgr::GetProjectFile("./settings.json"));
	g_HotkeySystem.LoadLocalFile(
	    exeDir / "hotkeys.json",
	    FileMgr::GetProjectFile("./hotkeys.json").Path());
	RemoteControl::LoadLocalConfig(
	    exeDir / "remote_control.json",
	    FileMgr::GetProjectFile("./remote_control.json").Path());
	if (auto* hideConsoleCmd = Commands::GetCommand<BoolCommand>("hideconsole"_J); hideConsoleCmd && hideConsoleCmd->GetState())
		LogHelper::SetConsoleVisible(false);

	if (!Renderer::Init())
	{
		LOG(FATAL) << "Failed to initialize standalone DX11 renderer.";
		LogHelper::Destroy();
		g_ShutdownDone.store(true);
		SetConsoleCtrlHandler(ConsoleCtrlHandler, FALSE);
		return EXIT_FAILURE;
	}

	GUI::Init();
	g_HotkeySystem.StartGlobalHooks();
	Commands::EnableBoolCommands();
	DmaSession::Init();
	RemoteControl::Init();

	Notifications::Show("SafeYimV2 DMA", "Standalone DMA client started", NotificationType::Success);

	while (g_Running && Renderer::Tick())
	{
		g_HotkeySystem.ProcessGlobalInputs();
		RemoteControl::Tick();
		Settings::Tick();
	}

	LOG(INFO) << "Shutting down SafeYimV2 DMA...";
	g_Running = false;

	g_HotkeySystem.StopGlobalHooks();
	g_HotkeySystem.SaveLocalFile();
	RemoteControl::SaveLocalConfig();
	Settings::Tick();
	RemoteControl::Shutdown();
	DmaSession::Shutdown();
	Commands::Shutdown();
	Renderer::Destroy();
	LogHelper::Destroy();
	g_ShutdownDone.store(true);
	SetConsoleCtrlHandler(ConsoleCtrlHandler, FALSE);

	return EXIT_SUCCESS;
}
