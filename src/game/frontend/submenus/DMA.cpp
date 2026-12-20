#include "DMA.hpp"
#include "core/commands/BoolCommand.hpp"
#include "core/commands/Commands.hpp"
#include "core/commands/IntCommand.hpp"
#include "core/commands/StringCommand.hpp"
#include "game/backend/DmaSession.hpp"
#include "game/backend/RemoteControl.hpp"
#include "game/backend/Self.hpp"
#include "game/frontend/items/Items.hpp"
#include "game/pointers/Pointers.hpp"

#include <algorithm>
#include <cstring>

namespace YimMenu::Submenus
{
	namespace
	{
		class HideConsoleCommand : public BoolCommand
		{
		public:
			using BoolCommand::BoolCommand;

		protected:
			void OnEnable() override
			{
				LogHelper::SetConsoleVisible(false);
			}

			void OnDisable() override
			{
				LogHelper::SetConsoleVisible(true);
			}
		};

		static HideConsoleCommand _HideConsole{
		    "hideconsole",
		    "Hide Console",
		    "Hides the application console window",
		    false};
	}

	DMA::DMA() :
	    #define ICON_FA_SERVER "\xef\x88\xb3"
	    Submenu::Submenu("Status", ICON_FA_SERVER)
	{
		// =====================================================================
		// Tab 1: DMA (formerly Connection)
		// =====================================================================
		auto dmaCategory = std::make_shared<Category>("DMA");
		auto statusGroup = std::make_shared<Group>("Status", -1);
		auto settingsGroup = std::make_shared<Group>("Settings", -1);
		auto offsetsGroup = std::make_shared<Group>("Offsets", -1);

		statusGroup->AddItem(std::make_shared<ImGuiItem>([] {
			const bool isRemote = RemoteControl::IsClientConnected();

			DmaState state = DmaState::Disconnected;
			std::string msg;
			std::uint32_t pid = 0;
			std::string gameVersion;
			std::string onlineVersion;
			std::uintptr_t pedPtr = 0;
			std::uintptr_t vehiclePtr = 0;
			std::uint32_t playerId = 0;
			std::uintptr_t pedFactory = 0;
			std::uintptr_t networkPlayerMgr = 0;
			std::uintptr_t scriptGlobals = 0;

			if (isRemote)
			{
				const auto remote = RemoteControl::GetRemoteDmaStatus();
				state = remote.State;
				msg = remote.StatusMessage;
				pid = remote.Pid;
				gameVersion = remote.GameVersion;
				onlineVersion = remote.OnlineVersion;
				pedPtr = remote.PedPtr;
				vehiclePtr = remote.VehiclePtr;
				playerId = remote.PlayerId;
				pedFactory = remote.PedFactory;
				networkPlayerMgr = remote.NetworkPlayerMgr;
				scriptGlobals = remote.ScriptGlobals;
			}
			else
			{
				state = DmaSession::GetState();
				msg = DmaSession::GetStatusMessage();
				pid = DmaSession::GetPid();
				gameVersion = DmaSession::GetGameVersion();
				onlineVersion = DmaSession::GetOnlineVersion();
				pedPtr = Self::GetPedPtr();
				vehiclePtr = Self::GetVehiclePtr();
				playerId = static_cast<std::uint32_t>(Self::GetPlayerId());
				pedFactory = Pointers.PedFactory;
				networkPlayerMgr = Pointers.NetworkPlayerMgr;
				scriptGlobals = Pointers.ScriptGlobals;
			}

			ImVec4 color{0.7f, 0.7f, 0.7f, 1.0f};
			const char* label = "Disconnected";
			switch (state)
			{
			case DmaState::Connected:
				color = ImVec4(0.3f, 0.85f, 0.4f, 1.0f);
				label = "Connected";
				break;
			case DmaState::Connecting:
				color = ImVec4(0.95f, 0.75f, 0.2f, 1.0f);
				label = "Connecting";
				break;
			case DmaState::Error:
				color = ImVec4(0.95f, 0.35f, 0.35f, 1.0f);
				label = "Error";
				break;
			case DmaState::Disconnected:
			default:
				break;
			}

			if (isRemote)
				ImGui::TextColored(ImVec4(0.45f, 0.78f, 1.0f, 1.0f), "Source: Remote Server");

			ImGui::TextColored(color, "State: %s", label);
			ImGui::TextWrapped("%s", msg.c_str());

			if (state == DmaState::Connected)
			{
				ImGui::Separator();
				ImGui::Text("PID: %u", pid);
				if (!gameVersion.empty())
					ImGui::Text("Game Version: %s (Online %s)", gameVersion.c_str(), onlineVersion.c_str());
				ImGui::Text("Local Ped: 0x%llX", static_cast<unsigned long long>(pedPtr));
				ImGui::Text("Vehicle Ptr: 0x%llX", static_cast<unsigned long long>(vehiclePtr));
				ImGui::Text("Player ID: %u", static_cast<unsigned int>(playerId));
				ImGui::Text("PedFactory: 0x%llX", static_cast<unsigned long long>(pedFactory));
				ImGui::Text("NetworkPlayerMgr: 0x%llX", static_cast<unsigned long long>(networkPlayerMgr));
				ImGui::Text("ScriptGlobals: 0x%llX", static_cast<unsigned long long>(scriptGlobals));
			}
		}));

		settingsGroup->AddItem(std::make_shared<StringCommandItem>("dmadevice"_J));
		settingsGroup->AddItem(std::make_shared<StringCommandItem>("dmaprocess"_J));
		settingsGroup->AddItem(std::make_shared<BoolCommandItem>("dmaautoconnect"_J));
		settingsGroup->AddItem(std::make_shared<BoolCommandItem>("dmapreventsleep"_J));
		settingsGroup->AddItem(std::make_shared<BoolCommandItem>("hideconsole"_J));
		settingsGroup->AddItem(std::make_shared<CommandItem>("dmaconnect"_J));
		settingsGroup->AddItem(std::make_shared<CommandItem>("dmadisconnect"_J));

		offsetsGroup->AddItem(std::make_shared<ImGuiItem>([] {
			static char offsetBuffer[32] = "";
			auto cmd = Commands::GetCommand<IntCommand>("dmavehoffset"_J);
			if (!cmd)
				return;

			int currentVal = cmd->GetState();
			if (!ImGui::IsItemActive())
			{
				snprintf(offsetBuffer, sizeof(offsetBuffer), "0x%X", currentVal);
			}

			ImGui::SetNextItemWidth(150);
			if (ImGui::InputText("Ped->Vehicle Offset", offsetBuffer, sizeof(offsetBuffer)))
			{
				std::string str = offsetBuffer;
				while (!str.empty() && (str.front() == ' ' || str.front() == '\t'))
					str.erase(str.begin());
				while (!str.empty() && (str.back() == ' ' || str.back() == '\t'))
					str.pop_back();

				if (!str.empty())
				{
					try
					{
						int parsed = 0;
						if (str.starts_with("0x") || str.starts_with("0X"))
							parsed = std::stoi(str, nullptr, 16);
						else if (str.find_first_of("abcdefABCDEF") != std::string::npos)
							parsed = std::stoi(str, nullptr, 16);
						else
							parsed = std::stoi(str, nullptr, 10);

						if (parsed >= 0 && parsed <= 0x10000)
							cmd->SetState(parsed);
					}
					catch (...)
					{
					}
				}
			}
			ImGui::SameLine();
			ImGui::TextDisabled("(dec: %d, hex: 0x%X)", currentVal, currentVal);
		}));

		dmaCategory->AddItem(std::move(statusGroup));
		dmaCategory->AddItem(std::move(settingsGroup));
		dmaCategory->AddItem(std::move(offsetsGroup));
		AddCategory(std::move(dmaCategory));

		// =====================================================================
		// Tab 2: Share Control (WebSocket Server)
		// =====================================================================
		auto shareCategory = std::make_shared<Category>("Share Control");
		auto shareStatusGroup = std::make_shared<Group>("WebSocket Server Status", -1);
		auto shareSettingsGroup = std::make_shared<Group>("Server Settings", -1);

		shareStatusGroup->AddItem(std::make_shared<ImGuiItem>([] {
			const bool running = RemoteControl::IsServerRunning();
			const auto statusMsg = RemoteControl::GetServerStatusMessage();
			const auto clients = RemoteControl::GetAuthenticatedClientCount();

			const ImVec4 col = running
			    ? ImVec4(0.3f, 0.85f, 0.4f, 1.0f)
			    : ImVec4(0.7f, 0.7f, 0.7f, 1.0f);

			ImGui::TextColored(col, "Server: %s", running ? "Running" : "Stopped");
			ImGui::TextWrapped("%s", statusMsg.c_str());
			if (running)
			{
				ImGui::Separator();
				ImGui::Text("Port: %u", static_cast<unsigned int>(RemoteControl::GetServerPort()));
				ImGui::Text("Connected Clients: %zu", clients);
			}
		}));

		shareSettingsGroup->AddItem(std::make_shared<BoolCommandItem>("sharecontrolenabled"_J, "Enable WebSocket Server"));
		shareSettingsGroup->AddItem(std::make_shared<ImGuiItem>([] {
			auto* portCmd = Commands::GetCommand<IntCommand>("sharecontrolport"_J);
			auto* pwdCmd = Commands::GetCommand<StringCommand>("sharecontrolpassword"_J);

			if (portCmd)
			{
				int port = portCmd->GetState();
				ImGui::SetNextItemWidth(150.0f);
				if (ImGui::InputInt("Server Port##SharePort", &port))
				{
					port = std::clamp(port, 1, 65535);
					portCmd->SetState(port);
				}
			}

			if (pwdCmd)
			{
				static char pwdBuf[128] = "";
				static bool showPwd = false;

				const std::string cur = pwdCmd->GetString();
				if (cur != pwdBuf)
				{
					std::strncpy(pwdBuf, cur.c_str(), sizeof(pwdBuf) - 1);
					pwdBuf[sizeof(pwdBuf) - 1] = '\0';
				}

				ImGui::SetNextItemWidth(220.0f);
				const ImGuiInputTextFlags flags = showPwd ? 0 : ImGuiInputTextFlags_Password;
				if (ImGui::InputTextWithHint("Password##SharePwd", "Operation password", pwdBuf, sizeof(pwdBuf), flags))
				{
					pwdCmd->SetStringValue(pwdBuf);
				}
				ImGui::SameLine();
				ImGui::Checkbox("Show##ShareShowPwd", &showPwd);
			}

			ImGui::Spacing();
			ImGui::TextDisabled("Password is checked on every remote operation.");
			ImGui::TextDisabled("Manual changes on this device are pushed to connected clients.");
			if (const auto localPath = RemoteControl::GetLocalConfigPath(); !localPath.empty())
			{
				const auto pathUtf8 = localPath.u8string();
				ImGui::TextDisabled("Saved locally (with password): %s", reinterpret_cast<const char*>(pathUtf8.c_str()));
			}
		}));

		shareCategory->AddItem(std::move(shareStatusGroup));
		shareCategory->AddItem(std::move(shareSettingsGroup));
		AddCategory(std::move(shareCategory));

		// =====================================================================
		// Tab 3: Remote Control (WebSocket Client)
		// =====================================================================
		auto remoteCategory = std::make_shared<Category>("Remote Control");
		auto remoteStatusGroup = std::make_shared<Group>("Connection Status", -1);
		auto remoteSettingsGroup = std::make_shared<Group>("Remote Server", -1);

		remoteStatusGroup->AddItem(std::make_shared<ImGuiItem>([] {
			const auto state = RemoteControl::GetClientState();
			const auto msg = RemoteControl::GetClientStatusMessage();
			const int ping = RemoteControl::GetPingMs();

			ImVec4 color{0.7f, 0.7f, 0.7f, 1.0f};
			const char* label = "Disconnected";
			switch (state)
			{
			case RemoteClientState::Connected:
				color = ImVec4(0.3f, 0.85f, 0.4f, 1.0f);
				label = "Connected";
				break;
			case RemoteClientState::Connecting:
				color = ImVec4(0.95f, 0.75f, 0.2f, 1.0f);
				label = "Connecting";
				break;
			case RemoteClientState::Error:
				color = ImVec4(0.95f, 0.35f, 0.35f, 1.0f);
				label = "Error";
				break;
			case RemoteClientState::Disconnected:
			default:
				break;
			}

			ImGui::TextColored(color, "State: %s", label);
			ImGui::TextWrapped("%s", msg.c_str());

			if (state == RemoteClientState::Connected)
			{
				ImGui::Separator();
				if (ping >= 0)
				{
					ImVec4 pingCol = ImVec4(0.3f, 0.85f, 0.4f, 1.0f);
					if (ping >= 150)
						pingCol = ImVec4(0.95f, 0.35f, 0.35f, 1.0f);
					else if (ping >= 60)
						pingCol = ImVec4(0.95f, 0.75f, 0.2f, 1.0f);
					ImGui::TextColored(pingCol, "Ping: %d ms", ping);
				}
				else
				{
					ImGui::TextDisabled("Ping: measuring...");
				}
			}
		}));

		remoteSettingsGroup->AddItem(std::make_shared<ImGuiItem>([] {
			auto* ipCmd = Commands::GetCommand<StringCommand>("remotecontrolip"_J);
			auto* portCmd = Commands::GetCommand<IntCommand>("remotecontrolport"_J);
			auto* pwdCmd = Commands::GetCommand<StringCommand>("remotecontrolpassword"_J);

			if (ipCmd)
			{
				static char ipBuf[128] = "";
				const std::string cur = ipCmd->GetString();
				if (cur != ipBuf)
				{
					std::strncpy(ipBuf, cur.c_str(), sizeof(ipBuf) - 1);
					ipBuf[sizeof(ipBuf) - 1] = '\0';
				}
				ImGui::SetNextItemWidth(220.0f);
				if (ImGui::InputTextWithHint("IP Address##RemoteIp", "e.g. 192.168.1.10", ipBuf, sizeof(ipBuf)))
				{
					ipCmd->SetStringValue(ipBuf);
				}
			}

			if (portCmd)
			{
				int port = portCmd->GetState();
				ImGui::SetNextItemWidth(150.0f);
				if (ImGui::InputInt("Port##RemotePort", &port))
				{
					port = std::clamp(port, 1, 65535);
					portCmd->SetState(port);
				}
			}

			if (pwdCmd)
			{
				static char pwdBuf[128] = "";
				static bool showPwd = false;
				const std::string cur = pwdCmd->GetString();
				if (cur != pwdBuf)
				{
					std::strncpy(pwdBuf, cur.c_str(), sizeof(pwdBuf) - 1);
					pwdBuf[sizeof(pwdBuf) - 1] = '\0';
				}
				ImGui::SetNextItemWidth(220.0f);
				const ImGuiInputTextFlags flags = showPwd ? 0 : ImGuiInputTextFlags_Password;
				if (ImGui::InputTextWithHint("Password##RemotePwd", "Operation password", pwdBuf, sizeof(pwdBuf), flags))
				{
					pwdCmd->SetStringValue(pwdBuf);
				}
				ImGui::SameLine();
				ImGui::Checkbox("Show##RemoteShowPwd", &showPwd);
			}

			ImGui::Spacing();
			const bool active = RemoteControl::IsClientActiveOrConnecting();
			if (ImGui::Button(active ? "Reconnect##RemoteConn" : "Connect##RemoteConn"))
			{
				RemoteControl::ConnectClient();
			}
			ImGui::SameLine();
			ImGui::BeginDisabled(!active);
			if (ImGui::Button("Disconnect##RemoteDisc"))
			{
				RemoteControl::DisconnectClient();
			}
			ImGui::EndDisabled();

			ImGui::Spacing();
			ImGui::TextDisabled("All controlled features sync using the configured password.");
			ImGui::TextDisabled("Hotkeys remain local and are not synchronized.");
			if (const auto localPath = RemoteControl::GetLocalConfigPath(); !localPath.empty())
			{
				const auto pathUtf8 = localPath.u8string();
				ImGui::TextDisabled("IP & Port saved locally (password not saved): %s", reinterpret_cast<const char*>(pathUtf8.c_str()));
			}
		}));

		remoteCategory->AddItem(std::move(remoteStatusGroup));
		remoteCategory->AddItem(std::move(remoteSettingsGroup));
		AddCategory(std::move(remoteCategory));
	}
}
