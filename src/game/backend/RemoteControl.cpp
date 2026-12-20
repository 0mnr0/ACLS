#include "RemoteControl.hpp"

#include "core/commands/BoolCommand.hpp"
#include "core/commands/Command.hpp"
#include "core/commands/Commands.hpp"
#include "core/commands/FloatCommand.hpp"
#include "core/commands/IntCommand.hpp"
#include "core/commands/ListCommand.hpp"
#include "core/commands/StringCommand.hpp"
#include "core/frontend/Notifications.hpp"
#include "core/util/Joaat.hpp"
#include "game/backend/Self.hpp"
#include "game/pointers/Pointers.hpp"

#include <algorithm>
#include <fstream>

namespace YimMenu
{
	namespace
	{
		thread_local bool tl_ApplyingRemoteState = false;

		struct ScopedRemoteApplyGuard
		{
			bool prev;
			ScopedRemoteApplyGuard() :
			    prev(tl_ApplyingRemoteState)
			{
				tl_ApplyingRemoteState = true;
			}
			~ScopedRemoteApplyGuard()
			{
				tl_ApplyingRemoteState = prev;
			}
		};

		// Share Control (Server) settings
		static BoolCommand _ShareControlEnabled{
		    "sharecontrolenabled",
		    "Enable WebSocket Server",
		    "Allow remote devices to connect and control this device over WebSocket",
		    false};

		static IntCommand _ShareControlPort{
		    "sharecontrolport",
		    "Server Port",
		    "TCP port for the Share Control WebSocket server",
		    1,
		    65535,
		    8765};

		static StringCommand _ShareControlPassword{
		    "sharecontrolpassword",
		    "Operation Password",
		    "Password required for every remote operation",
		    ""};

		// Remote Control (Client) settings
		static StringCommand _RemoteControlIp{
		    "remotecontrolip",
		    "Server IP",
		    "IP address or hostname of the Share Control server",
		    "127.0.0.1"};

		static IntCommand _RemoteControlPort{
		    "remotecontrolport",
		    "Server Port",
		    "TCP port of the Share Control server",
		    1,
		    65535,
		    8765};

		class NonSavedStringCommand : public StringCommand
		{
		public:
			using StringCommand::StringCommand;

			bool ShouldSaveState() const override
			{
				return false;
			}
		};

		static NonSavedStringCommand _RemoteControlPassword{
		    "remotecontrolpassword",
		    "Password",
		    "Password sent with every operation to the Share Control server",
		    ""};
	}

	RemoteControl::~RemoteControl()
	{
		ShutdownImpl();
	}

	std::int64_t RemoteControl::NowSteadyMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
		    std::chrono::steady_clock::now().time_since_epoch())
		    .count();
	}

	bool RemoteControl::IsApplyingRemoteState()
	{
		return tl_ApplyingRemoteState;
	}

	bool RemoteControl::IsSyncableCommand(const std::string& name)
	{
		if (name.empty())
			return false;
		if (name == "styleselector" || name == "$onboardingcomplete" || name == "hideconsole")
			return false;
		if (name.starts_with("sharecontrol") || name.starts_with("remotecontrol"))
			return false;
		return true;
	}

	std::string RemoteControl::GetServerStatusMessage()
	{
		auto& inst = GetInstance();
		std::lock_guard lock(inst.m_StatusMutex);
		return inst.m_ServerStatusMessage;
	}

	std::string RemoteControl::GetClientStatusMessage()
	{
		auto& inst = GetInstance();
		std::lock_guard lock(inst.m_StatusMutex);
		return inst.m_ClientStatusMessage;
	}

	RemoteDmaStatus RemoteControl::GetRemoteDmaStatus()
	{
		auto& inst = GetInstance();
		std::lock_guard lock(inst.m_StatusMutex);
		return inst.m_RemoteDmaStatus;
	}

	bool RemoteControl::LoadLocalConfig(const std::filesystem::path& primaryPath, const std::filesystem::path& fallbackPath)
	{
		return GetInstance().LoadLocalConfigImpl(primaryPath, fallbackPath);
	}

	bool RemoteControl::SaveLocalConfig()
	{
		return GetInstance().SaveLocalConfigImpl();
	}

	std::filesystem::path RemoteControl::GetLocalConfigPath()
	{
		auto& inst = GetInstance();
		std::lock_guard lock(inst.m_LocalConfigMutex);
		return inst.m_LocalConfigPath;
	}

	RemoteControl::PersistedConfig RemoteControl::CaptureCurrentConfig() const
	{
		PersistedConfig cfg{};
		if (auto* hideConsoleCmd = Commands::GetCommand<BoolCommand>("hideconsole"_J))
			cfg.HideConsole = hideConsoleCmd->GetState();
		cfg.ShareEnabled = _ShareControlEnabled.GetState();
		cfg.SharePort = std::clamp(_ShareControlPort.GetState(), 1, 65535);
		cfg.SharePassword = _ShareControlPassword.GetString();
		cfg.RemoteIp = _RemoteControlIp.GetString();
		cfg.RemotePort = std::clamp(_RemoteControlPort.GetState(), 1, 65535);
		return cfg;
	}

	void RemoteControl::ApplyLoadedConfig(const nlohmann::json& data)
	{
		if (data.contains("hide_console") && data["hide_console"].is_boolean())
		{
			if (auto* hideConsoleCmd = Commands::GetCommand<BoolCommand>("hideconsole"_J))
				hideConsoleCmd->SetStateMirrorOnly(data["hide_console"].get<bool>());
		}

		if (data.contains("share_control") && data["share_control"].is_object())
		{
			const auto& share = data["share_control"];
			if (share.contains("enabled") && share["enabled"].is_boolean())
				_ShareControlEnabled.SetStateMirrorOnly(share["enabled"].get<bool>());
			if (share.contains("port") && share["port"].is_number_integer())
				_ShareControlPort.SetStateMirrorOnly(std::clamp(share["port"].get<int>(), 1, 65535));
			if (share.contains("password") && share["password"].is_string())
				_ShareControlPassword.SetStringValueMirrorOnly(share["password"].get<std::string>());
		}

		if (data.contains("remote_control") && data["remote_control"].is_object())
		{
			const auto& remote = data["remote_control"];
			if (remote.contains("ip") && remote["ip"].is_string())
				_RemoteControlIp.SetStringValueMirrorOnly(remote["ip"].get<std::string>());
			if (remote.contains("port") && remote["port"].is_number_integer())
				_RemoteControlPort.SetStateMirrorOnly(std::clamp(remote["port"].get<int>(), 1, 65535));
			// Password for Remote Control is intentionally never loaded from disk.
		}

		RefreshCachedPasswords();
	}

	bool RemoteControl::LoadLocalConfigImpl(const std::filesystem::path& primaryPath, const std::filesystem::path& fallbackPath)
	{
		const auto normalizedPrimary = primaryPath.empty() ? std::filesystem::path{} : primaryPath.lexically_normal();
		const auto normalizedFallback = fallbackPath.empty() ? std::filesystem::path{} : fallbackPath.lexically_normal();

		bool primaryMissingHideConsole = false;
		auto tryLoadFrom = [this](const std::filesystem::path& path, bool* outMissingHideConsole = nullptr) -> bool {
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
					LOG(WARNING) << "Failed to open remote control config for reading: " << path.string();
					return false;
				}

				nlohmann::json data;
				file >> data;
				if (!data.is_object())
				{
					LOG(WARNING) << "Invalid JSON root in remote control config: " << path.string();
					return false;
				}

				if (outMissingHideConsole)
					*outMissingHideConsole = !data.contains("hide_console");

				ApplyLoadedConfig(data);
				return true;
			}
			catch (const std::exception& e)
			{
				LOG(WARNING) << "Failed to load remote control config (" << path.string() << "): " << e.what();
				return false;
			}
		};

		if (!normalizedPrimary.empty() && tryLoadFrom(normalizedPrimary, &primaryMissingHideConsole))
		{
			const PersistedConfig cfg = CaptureCurrentConfig();
			{
				std::lock_guard lock(m_LocalConfigMutex);
				m_LocalConfigPath = normalizedPrimary;
				m_LastSavedConfig = cfg;
				m_HasSavedConfigSnapshot = true;
			}
			if (primaryMissingHideConsole)
				SaveLocalConfigImpl();
			LOG(INFO) << "Loaded local remote control config from: " << normalizedPrimary.string();
			return true;
		}

		const bool loadedFallback = (!normalizedFallback.empty() && normalizedFallback != normalizedPrimary && tryLoadFrom(normalizedFallback));
		if (loadedFallback)
			LOG(INFO) << "Loaded remote control config from fallback file: " << normalizedFallback.string();

		if (!normalizedPrimary.empty())
		{
			{
				std::lock_guard lock(m_LocalConfigMutex);
				m_LocalConfigPath = normalizedPrimary;
			}
			if (SaveLocalConfigImpl())
			{
				LOG(INFO) << "Saved local remote control config to: " << normalizedPrimary.string();
				return true;
			}
		}

		if (!normalizedFallback.empty() && normalizedFallback != normalizedPrimary)
		{
			{
				std::lock_guard lock(m_LocalConfigMutex);
				m_LocalConfigPath = normalizedFallback;
			}
			if (loadedFallback)
			{
				const PersistedConfig cfg = CaptureCurrentConfig();
				{
					std::lock_guard lock(m_LocalConfigMutex);
					m_LastSavedConfig = cfg;
					m_HasSavedConfigSnapshot = true;
				}
				LOG(INFO) << "Using fallback local remote control config: " << normalizedFallback.string();
				return true;
			}
			if (SaveLocalConfigImpl())
			{
				LOG(INFO) << "Using fallback local remote control config: " << normalizedFallback.string();
				return true;
			}
		}

		const PersistedConfig cfg = CaptureCurrentConfig();
		{
			std::lock_guard lock(m_LocalConfigMutex);
			m_LastSavedConfig = cfg;
			m_HasSavedConfigSnapshot = true;
		}
		return false;
	}

	bool RemoteControl::SaveLocalConfigImpl()
	{
		const PersistedConfig cfg = CaptureCurrentConfig();
		std::lock_guard lock(m_LocalConfigMutex);

		if (m_LocalConfigPath.empty())
			return false;

		try
		{
			if (m_LocalConfigPath.has_parent_path())
			{
				std::error_code ec;
				std::filesystem::create_directories(m_LocalConfigPath.parent_path(), ec);
			}

			nlohmann::json data = {
			    {"hide_console", cfg.HideConsole},
			    {"share_control", {
			        {"enabled", cfg.ShareEnabled},
			        {"port", cfg.SharePort},
			        {"password", cfg.SharePassword}}},
			    {"remote_control", {
			        {"ip", cfg.RemoteIp},
			        {"port", cfg.RemotePort}}}};
			const std::string payload = data.dump(4);

			std::filesystem::path tmpPath = m_LocalConfigPath;
			tmpPath += L".tmp";

			{
				std::ofstream file(tmpPath, std::ios::out | std::ios::trunc | std::ios::binary);
				if (!file.is_open())
				{
					LOG(WARNING) << "Failed to open temp remote control config for writing: " << tmpPath.string();
					return false;
				}

				file.write(payload.data(), static_cast<std::streamsize>(payload.size()));
				file.flush();
				if (!file.good())
				{
					LOG(WARNING) << "Failed while writing temp remote control config: " << tmpPath.string();
					file.close();
					std::error_code rmEc;
					std::filesystem::remove(tmpPath, rmEc);
					return false;
				}
			}

			if (!MoveFileExW(tmpPath.c_str(), m_LocalConfigPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
			{
				std::error_code rmEc;
				std::filesystem::remove(tmpPath, rmEc);

				// Fallback to direct write if atomic replace failed (e.g. antivirus/filesystem lock)
				std::ofstream directFile(m_LocalConfigPath, std::ios::out | std::ios::trunc | std::ios::binary);
				if (!directFile.is_open())
				{
					LOG(WARNING) << "Failed to save local remote control config: " << m_LocalConfigPath.string();
					return false;
				}
				directFile.write(payload.data(), static_cast<std::streamsize>(payload.size()));
				directFile.flush();
				if (!directFile.good())
				{
					LOG(WARNING) << "Failed while writing local remote control config: " << m_LocalConfigPath.string();
					return false;
				}
			}

			m_LastSavedConfig = cfg;
			m_HasSavedConfigSnapshot = true;
			return true;
		}
		catch (const std::exception& e)
		{
			LOG(WARNING) << "Failed to save local remote control config (" << m_LocalConfigPath.string() << "): " << e.what();
			return false;
		}
	}

	void RemoteControl::SaveLocalConfigIfChanged()
	{
		const PersistedConfig current = CaptureCurrentConfig();
		bool shouldSave = false;
		{
			std::lock_guard lock(m_LocalConfigMutex);
			shouldSave = !m_LocalConfigPath.empty() && (!m_HasSavedConfigSnapshot || current != m_LastSavedConfig);
		}
		if (shouldSave)
			SaveLocalConfigImpl();
	}

	std::string RemoteControl::GetCachedServerPassword() const
	{
		std::lock_guard lock(m_PasswordMutex);
		return m_CachedServerPassword;
	}

	std::string RemoteControl::GetCachedClientPassword() const
	{
		std::lock_guard lock(m_PasswordMutex);
		return m_CachedClientPassword;
	}

	void RemoteControl::RefreshCachedPasswords()
	{
		std::lock_guard lock(m_PasswordMutex);
		m_CachedServerPassword = _ShareControlPassword.GetString();
		m_CachedClientPassword = _RemoteControlPassword.GetString();
	}

	void RemoteControl::InitImpl()
	{
		if (m_Initialized.exchange(true))
			return;

		RefreshCachedPasswords();
		m_LastServerPort = _ShareControlPort.GetState();
		if (_ShareControlEnabled.GetState())
			StartServerInternal();
	}

	void RemoteControl::ShutdownImpl()
	{
		if (!m_Initialized.exchange(false))
			return;

		DisconnectClientImpl();
		StopServerInternal();
	}

	void RemoteControl::StartServerInternal()
	{
		// Mutually exclusive with Remote Control client
		if (IsClientActiveOrConnecting())
			DisconnectClientImpl();

		RefreshCachedPasswords();
		const int portVal = std::clamp(_ShareControlPort.GetState(), 1, 65535);
		const auto port = static_cast<std::uint16_t>(portVal);
		m_LastServerPort = portVal;

		{
			std::lock_guard lock(m_ServerClientsMutex);
			m_AuthenticatedClients.clear();
			m_AuthenticatedClientCount.store(0);
		}
		{
			std::lock_guard lock(m_ServerIncomingMutex);
			m_ServerIncoming.clear();
		}

		Net::WebSocketServer::Callbacks cbs{};
		cbs.OnClientConnected = [this](Net::ClientId id) { OnServerClientConnected(id); };
		cbs.OnClientDisconnected = [this](Net::ClientId id) { OnServerClientDisconnected(id); };
		cbs.OnTextMessage = [this](Net::ClientId id, const std::string& msg) { OnServerTextMessage(id, msg); };

		if (m_Server.Start(port, std::move(cbs)))
		{
			{
				std::lock_guard lock(m_StatusMutex);
				m_ServerStatusMessage = "Listening on 0.0.0.0:" + std::to_string(port);
			}
			LOG(INFO) << "Share Control WebSocket server started on port " << port;
		}
		else
		{
			const std::string err = m_Server.GetLastError();
			{
				std::lock_guard lock(m_StatusMutex);
				m_ServerStatusMessage = err.empty() ? "Failed to start server" : err;
			}
			LOG(WARNING) << "Share Control server failed to start: " << err;
			_ShareControlEnabled.SetState(false);
		}

		SaveLocalConfigIfChanged();
	}

	void RemoteControl::StopServerInternal()
	{
		const bool wasRunning = m_Server.IsRunning();
		m_Server.Stop();

		{
			std::lock_guard lock(m_ServerClientsMutex);
			m_AuthenticatedClients.clear();
			m_AuthenticatedClientCount.store(0);
		}
		{
			std::lock_guard lock(m_ServerIncomingMutex);
			m_ServerIncoming.clear();
		}
		{
			std::lock_guard lock(m_StatusMutex);
			m_ServerStatusMessage = "Stopped";
		}

		if (wasRunning)
			LOG(INFO) << "Share Control WebSocket server stopped";
	}

	void RemoteControl::RestartServerIfRunning()
	{
		auto& inst = GetInstance();
		if (inst.m_Server.IsRunning())
		{
			inst.StopServerInternal();
			inst.StartServerInternal();
		}
	}

	void RemoteControl::ConnectClientImpl()
	{
		// Mutually exclusive with Share Control server
		if (_ShareControlEnabled.GetState() || m_Server.IsRunning())
		{
			_ShareControlEnabled.SetState(false);
			StopServerInternal();
		}

		RefreshCachedPasswords();
		const std::string host = _RemoteControlIp.GetString();
		const int portVal = std::clamp(_RemoteControlPort.GetState(), 1, 65535);
		const auto port = static_cast<std::uint16_t>(portVal);

		if (host.empty())
		{
			m_ClientState.store(RemoteClientState::Error);
			std::lock_guard lock(m_StatusMutex);
			m_ClientStatusMessage = "Server IP is empty";
			return;
		}

		m_Client.Disconnect();
		m_PingMs.store(-1);
		m_ClientAuthReceived.store(false);
		m_ClientState.store(RemoteClientState::Connecting);
		{
			std::lock_guard lock(m_ClientIncomingMutex);
			m_ClientIncoming.clear();
		}
		{
			std::lock_guard lock(m_PendingSendMutex);
			m_PendingClientSends.clear();
		}
		{
			std::lock_guard lock(m_StatusMutex);
			m_ClientStatusMessage = "Connecting to " + host + ":" + std::to_string(port) + "...";
			m_RemoteDmaStatus = RemoteDmaStatus{};
		}

		Net::WebSocketClient::Callbacks cbs{};
		cbs.OnConnected = [this]() { OnClientConnected(); };
		cbs.OnDisconnected = [this](const std::string& reason) { OnClientDisconnected(reason); };
		cbs.OnTextMessage = [this](const std::string& msg) { OnClientTextMessage(msg); };

		m_Client.Connect(host, port, std::move(cbs));
		SaveLocalConfigIfChanged();
	}

	void RemoteControl::DisconnectClientImpl()
	{
		m_Client.Disconnect();
		m_ClientState.store(RemoteClientState::Disconnected);
		m_PingMs.store(-1);
		m_ClientAuthReceived.store(false);
		{
			std::lock_guard lock(m_ClientIncomingMutex);
			m_ClientIncoming.clear();
		}
		{
			std::lock_guard lock(m_PendingSendMutex);
			m_PendingClientSends.clear();
		}
		{
			std::lock_guard lock(m_StatusMutex);
			m_ClientStatusMessage = "Disconnected";
			m_RemoteDmaStatus = RemoteDmaStatus{};
		}
	}

	// =========================================================================
	// Server WebSocket callbacks (WS thread)
	// =========================================================================

	void RemoteControl::OnServerClientConnected(Net::ClientId clientId)
	{
		LOG(INFO) << "Share Control: client #" << clientId << " connected";
	}

	void RemoteControl::OnServerClientDisconnected(Net::ClientId clientId)
	{
		{
			std::lock_guard lock(m_ServerClientsMutex);
			m_AuthenticatedClients.erase(clientId);
			m_AuthenticatedClientCount.store(m_AuthenticatedClients.size());
		}
		LOG(INFO) << "Share Control: client #" << clientId << " disconnected";
	}

	void RemoteControl::OnServerTextMessage(Net::ClientId clientId, const std::string& message)
	{
		// Fast-path ping/pong directly on WS thread for accurate RTT measurement
		try
		{
			auto j = nlohmann::json::parse(message);
			if (j.is_object() && j.value("type", "") == "ping")
			{
				const std::string providedPwd = j.value("password", "");
				const std::string expectedPwd = GetCachedServerPassword();
				if (providedPwd == expectedPwd)
				{
					nlohmann::json pong = {
					    {"type", "pong"},
					    {"ts", j.value("ts", static_cast<std::int64_t>(0))}};
					m_Server.SendText(clientId, pong.dump());
				}
				else
				{
					nlohmann::json err = {
					    {"type", "auth_error"},
					    {"message", "Invalid password"}};
					m_Server.SendText(clientId, err.dump());
				}
				return;
			}
		}
		catch (...)
		{
			return;
		}

		std::lock_guard lock(m_ServerIncomingMutex);
		m_ServerIncoming.push_back({clientId, message});
	}

	// =========================================================================
	// Client WebSocket callbacks (WS thread)
	// =========================================================================

	void RemoteControl::OnClientConnected()
	{
		// Immediately send sync_request with password
		nlohmann::json req = {
		    {"type", "sync_request"},
		    {"password", GetCachedClientPassword()}};
		m_Client.SendText(req.dump());
	}

	void RemoteControl::OnClientDisconnected(const std::string& reason)
	{
		m_PingMs.store(-1);
		m_ClientAuthReceived.store(false);
		if (reason.empty())
		{
			m_ClientState.store(RemoteClientState::Disconnected);
			std::lock_guard lock(m_StatusMutex);
			m_ClientStatusMessage = "Disconnected";
		}
		else
		{
			m_ClientState.store(RemoteClientState::Error);
			std::lock_guard lock(m_StatusMutex);
			m_ClientStatusMessage = reason;
		}
	}

	void RemoteControl::OnClientTextMessage(const std::string& message)
	{
		// Fast-path pong directly on WS thread for accurate RTT measurement
		try
		{
			auto j = nlohmann::json::parse(message);
			if (j.is_object() && j.value("type", "") == "pong")
			{
				const auto ts = j.value("ts", static_cast<std::int64_t>(0));
				if (ts > 0)
				{
					const auto rtt = std::max<std::int64_t>(0, NowSteadyMs() - ts);
					m_PingMs.store(static_cast<int>(rtt));
				}
				return;
			}
		}
		catch (...)
		{
			return;
		}

		std::lock_guard lock(m_ClientIncomingMutex);
		m_ClientIncoming.push_back(message);
	}

	// =========================================================================
	// Main-thread Tick & Sync Logic
	// =========================================================================

	void RemoteControl::TickImpl()
	{
		if (!m_Initialized.load())
			return;

		RefreshCachedPasswords();

		// Keep Share Control server in sync with toggle & port setting
		const bool wantServer = _ShareControlEnabled.GetState();
		const int desiredPort = std::clamp(_ShareControlPort.GetState(), 1, 65535);
		if (wantServer && !m_Server.IsRunning())
		{
			StartServerInternal();
		}
		else if (!wantServer && m_Server.IsRunning())
		{
			StopServerInternal();
		}
		else if (wantServer && m_Server.IsRunning() && desiredPort != m_LastServerPort)
		{
			StopServerInternal();
			StartServerInternal();
		}

		SaveLocalConfigIfChanged();

		if (m_Server.IsRunning())
		{
			ProcessServerPendingMessages();
			BroadcastDmaStatusIfChanged(false);
		}

		if (m_Client.IsConnected() || m_ClientState.load() == RemoteClientState::Connected || m_ClientState.load() == RemoteClientState::Connecting)
		{
			ProcessClientPendingMessages();

			if (m_ClientState.load() == RemoteClientState::Connected && m_Client.IsConnected())
			{
				const auto now = std::chrono::steady_clock::now();

				// Flush throttled outgoing command updates (e.g. float sliders)
				{
					std::vector<std::pair<std::string, nlohmann::json>> toSend;
					{
						std::lock_guard lock(m_PendingSendMutex);
						for (auto& [name, entry] : m_PendingClientSends)
						{
							if (entry.dirty && (now - entry.lastSent >= std::chrono::milliseconds(35)))
							{
								entry.dirty = false;
								entry.lastSent = now;
								toSend.emplace_back(name, entry.value);
							}
						}
					}

					const std::string pwd = _RemoteControlPassword.GetString();
					for (const auto& [name, val] : toSend)
					{
						nlohmann::json msg = {
						    {"type", "set_command"},
						    {"password", pwd},
						    {"name", name},
						    {"value", val}};
						m_Client.SendText(msg.dump());
					}
				}

				// Periodic ping every 1 second
				if (now - m_LastPingSent >= std::chrono::seconds(1))
				{
					SendClientPing();
				}
			}
		}
	}

	void RemoteControl::SendClientPing()
	{
		m_LastPingSent = std::chrono::steady_clock::now();
		nlohmann::json ping = {
		    {"type", "ping"},
		    {"password", _RemoteControlPassword.GetString()},
		    {"ts", NowSteadyMs()}};
		m_Client.SendText(ping.dump());
	}

	nlohmann::json RemoteControl::BuildDmaStatusJson()
	{
		return {
		    {"state", static_cast<int>(DmaSession::GetState())},
		    {"message", DmaSession::GetStatusMessage()},
		    {"pid", DmaSession::GetPid()},
		    {"game_version", DmaSession::GetGameVersion()},
		    {"online_version", DmaSession::GetOnlineVersion()},
		    {"ped_ptr", static_cast<std::uint64_t>(Self::GetPedPtr())},
		    {"vehicle_ptr", static_cast<std::uint64_t>(Self::GetVehiclePtr())},
		    {"player_id", static_cast<std::uint32_t>(Self::GetPlayerId())},
		    {"ped_factory", static_cast<std::uint64_t>(Pointers.PedFactory)},
		    {"network_player_mgr", static_cast<std::uint64_t>(Pointers.NetworkPlayerMgr)},
		    {"script_globals", static_cast<std::uint64_t>(Pointers.ScriptGlobals)}};
	}

	nlohmann::json RemoteControl::BuildStateSnapshot()
	{
		nlohmann::json cmdsJson = nlohmann::json::object();
		for (auto& [hash, cmd] : Commands::GetCommands())
		{
			if (!cmd || !IsSyncableCommand(cmd->GetName()))
				continue;

			if (auto* boolCmd = dynamic_cast<BoolCommand*>(cmd))
				cmdsJson[cmd->GetName()] = boolCmd->GetState();
			else if (auto* floatCmd = dynamic_cast<FloatCommand*>(cmd))
				cmdsJson[cmd->GetName()] = floatCmd->GetState();
			else if (auto* intCmd = dynamic_cast<IntCommand*>(cmd))
				cmdsJson[cmd->GetName()] = intCmd->GetState();
			else if (auto* strCmd = dynamic_cast<StringCommand*>(cmd))
				cmdsJson[cmd->GetName()] = strCmd->GetString();
			else if (auto* listCmd = dynamic_cast<ListCommand*>(cmd))
				cmdsJson[cmd->GetName()] = listCmd->GetState();
		}

		return {
		    {"type", "state_snapshot"},
		    {"commands", std::move(cmdsJson)},
		    {"dma_status", BuildDmaStatusJson()}};
	}

	void RemoteControl::BroadcastDmaStatusIfChanged(bool force)
	{
		if (m_AuthenticatedClientCount.load() == 0)
			return;

		const auto now = std::chrono::steady_clock::now();
		if (!force && (now - m_LastDmaStatusBroadcast < std::chrono::milliseconds(500)))
			return;
		m_LastDmaStatusBroadcast = now;

		nlohmann::json msg = {
		    {"type", "dma_status"},
		    {"dma_status", BuildDmaStatusJson()}};
		const std::string serialized = msg.dump();
		if (!force && serialized == m_LastDmaStatusSerialized)
			return;
		m_LastDmaStatusSerialized = serialized;

		std::vector<Net::ClientId> targets;
		{
			std::lock_guard lock(m_ServerClientsMutex);
			targets.assign(m_AuthenticatedClients.begin(), m_AuthenticatedClients.end());
		}
		for (const auto id : targets)
			m_Server.SendText(id, serialized);
	}

	void RemoteControl::BroadcastCommandUpdate(const std::string& name, const nlohmann::json& value)
	{
		if (!m_Server.IsRunning() || m_AuthenticatedClientCount.load() == 0)
			return;

		nlohmann::json msg = {
		    {"type", "command_update"},
		    {"name", name},
		    {"value", value}};
		const std::string serialized = msg.dump();

		std::vector<Net::ClientId> targets;
		{
			std::lock_guard lock(m_ServerClientsMutex);
			targets.assign(m_AuthenticatedClients.begin(), m_AuthenticatedClients.end());
		}
		for (const auto id : targets)
			m_Server.SendText(id, serialized);
	}

	void RemoteControl::ApplyCommandValueLocally(const std::string& name, const nlohmann::json& value, bool executeLocalSideEffects)
	{
		if (!IsSyncableCommand(name))
			return;

		Command* cmd = Commands::GetCommand(Joaat(name));
		if (!cmd)
			return;

		ScopedRemoteApplyGuard guard;

		if (auto* boolCmd = dynamic_cast<BoolCommand*>(cmd))
		{
			if (!value.is_boolean())
				return;
			const bool b = value.get<bool>();
			if (executeLocalSideEffects)
				boolCmd->SetState(b);
			else
				boolCmd->SetStateMirrorOnly(b);
		}
		else if (auto* floatCmd = dynamic_cast<FloatCommand*>(cmd))
		{
			if (!value.is_number())
				return;
			float v = value.get<float>();
			if (const auto mn = floatCmd->GetMinimum(); mn.has_value())
				v = std::max(v, *mn);
			if (const auto mx = floatCmd->GetMaximum(); mx.has_value())
				v = std::min(v, *mx);
			if (executeLocalSideEffects)
				floatCmd->SetState(v);
			else
				floatCmd->SetStateMirrorOnly(v);
		}
		else if (auto* intCmd = dynamic_cast<IntCommand*>(cmd))
		{
			if (!value.is_number_integer())
				return;
			int v = value.get<int>();
			if (const auto mn = intCmd->GetMinimum(); mn.has_value())
				v = std::max(v, *mn);
			if (const auto mx = intCmd->GetMaximum(); mx.has_value())
				v = std::min(v, *mx);
			if (executeLocalSideEffects)
				intCmd->SetState(v);
			else
				intCmd->SetStateMirrorOnly(v);
		}
		else if (auto* strCmd = dynamic_cast<StringCommand*>(cmd))
		{
			if (!value.is_string())
				return;
			const std::string s = value.get<std::string>();
			if (executeLocalSideEffects)
				strCmd->SetStringValue(s);
			else
				strCmd->SetStringValueMirrorOnly(s);
		}
		else if (auto* listCmd = dynamic_cast<ListCommand*>(cmd))
		{
			if (!value.is_number_integer())
				return;
			const int v = value.get<int>();
			if (executeLocalSideEffects)
				listCmd->SetState(v);
			else
				listCmd->SetStateMirrorOnly(v);
		}
	}

	void RemoteControl::ApplyDmaStatusJson(const nlohmann::json& s)
	{
		if (!s.is_object())
			return;

		RemoteDmaStatus status{};
		const int st = s.value("state", 0);
		if (st >= 0 && st <= 3)
			status.State = static_cast<DmaState>(st);
		status.StatusMessage = s.value("message", std::string{});
		status.Pid = s.value("pid", static_cast<std::uint32_t>(0));
		status.GameVersion = s.value("game_version", std::string{});
		status.OnlineVersion = s.value("online_version", std::string{});
		status.PedPtr = static_cast<std::uintptr_t>(s.value("ped_ptr", static_cast<std::uint64_t>(0)));
		status.VehiclePtr = static_cast<std::uintptr_t>(s.value("vehicle_ptr", static_cast<std::uint64_t>(0)));
		status.PlayerId = s.value("player_id", static_cast<std::uint32_t>(0));
		status.PedFactory = static_cast<std::uintptr_t>(s.value("ped_factory", static_cast<std::uint64_t>(0)));
		status.NetworkPlayerMgr = static_cast<std::uintptr_t>(s.value("network_player_mgr", static_cast<std::uint64_t>(0)));
		status.ScriptGlobals = static_cast<std::uintptr_t>(s.value("script_globals", static_cast<std::uint64_t>(0)));

		std::lock_guard lock(m_StatusMutex);
		m_RemoteDmaStatus = std::move(status);
	}

	void RemoteControl::ProcessServerPendingMessages()
	{
		std::deque<ServerIncomingMsg> queue;
		{
			std::lock_guard lock(m_ServerIncomingMutex);
			queue.swap(m_ServerIncoming);
		}

		const std::string expectedPassword = _ShareControlPassword.GetString();

		for (const auto& item : queue)
		{
			try
			{
				auto j = nlohmann::json::parse(item.payload);
				if (!j.is_object())
					continue;

				const std::string type = j.value("type", "");
				const std::string providedPassword = j.value("password", "");

				// Password is verified on EVERY operation
				if (providedPassword != expectedPassword)
				{
					nlohmann::json err = {
					    {"type", "auth_error"},
					    {"message", "Invalid password"}};
					m_Server.SendText(item.clientId, err.dump());
					continue;
				}

				if (type == "sync_request")
				{
					{
						std::lock_guard lock(m_ServerClientsMutex);
						m_AuthenticatedClients.insert(item.clientId);
						m_AuthenticatedClientCount.store(m_AuthenticatedClients.size());
					}
					m_Server.SendText(item.clientId, BuildStateSnapshot().dump());
				}
				else if (type == "set_command")
				{
					{
						std::lock_guard lock(m_ServerClientsMutex);
						m_AuthenticatedClients.insert(item.clientId);
						m_AuthenticatedClientCount.store(m_AuthenticatedClients.size());
					}

					const std::string name = j.value("name", "");
					if (!IsSyncableCommand(name) || !j.contains("value"))
						continue;

					ApplyCommandValueLocally(name, j["value"], true);
					// Broadcast authoritative state to all authenticated clients
					BroadcastCommandUpdate(name, j["value"]);
				}
				else if (type == "call_command")
				{
					{
						std::lock_guard lock(m_ServerClientsMutex);
						m_AuthenticatedClients.insert(item.clientId);
						m_AuthenticatedClientCount.store(m_AuthenticatedClients.size());
					}

					const std::string name = j.value("name", "");
					if (!IsSyncableCommand(name))
						continue;

					if (Command* cmd = Commands::GetCommand(Joaat(name)))
					{
						ScopedRemoteApplyGuard guard;
						cmd->Call();
					}
				}
			}
			catch (...)
			{
			}
		}
	}

	void RemoteControl::ProcessClientPendingMessages()
	{
		std::deque<std::string> queue;
		{
			std::lock_guard lock(m_ClientIncomingMutex);
			queue.swap(m_ClientIncoming);
		}

		for (const auto& payload : queue)
		{
			try
			{
				auto j = nlohmann::json::parse(payload);
				if (!j.is_object())
					continue;

				const std::string type = j.value("type", "");
				if (type == "auth_error")
				{
					const std::string msg = j.value("message", "Invalid password");
					if (!m_ClientAuthReceived.load())
					{
						// Failed initial handshake auth -> disconnect and show error
						m_Client.Disconnect();
						m_PingMs.store(-1);
						m_ClientState.store(RemoteClientState::Error);
						{
							std::lock_guard lock(m_StatusMutex);
							m_ClientStatusMessage = "Authentication failed: " + msg;
						}
						Notifications::Show("Remote Control", "Authentication failed: " + msg, NotificationType::Error);
					}
					else
					{
						// Server password changed mid-session
						{
							std::lock_guard lock(m_StatusMutex);
							m_ClientStatusMessage = "Operation rejected: " + msg;
						}
						Notifications::Show("Remote Control", "Operation rejected: " + msg, NotificationType::Error);
					}
				}
				else if (type == "state_snapshot")
				{
					m_ClientAuthReceived.store(true);
					m_ClientState.store(RemoteClientState::Connected);
					{
						std::lock_guard lock(m_StatusMutex);
						m_ClientStatusMessage = "Connected to " + _RemoteControlIp.GetString() + ":" + std::to_string(_RemoteControlPort.GetState());
					}

					if (j.contains("commands") && j["commands"].is_object())
					{
						for (auto& [name, val] : j["commands"].items())
							ApplyCommandValueLocally(name, val, false);
					}
					if (j.contains("dma_status"))
						ApplyDmaStatusJson(j["dma_status"]);

					SendClientPing();
				}
				else if (type == "command_update")
				{
					const std::string name = j.value("name", "");
					if (j.contains("value"))
						ApplyCommandValueLocally(name, j["value"], false);
				}
				else if (type == "dma_status")
				{
					if (j.contains("dma_status"))
						ApplyDmaStatusJson(j["dma_status"]);
				}
			}
			catch (...)
			{
			}
		}
	}

	bool RemoteControl::HandleLocalCommandValueChange(const std::string& name, const nlohmann::json& value)
	{
		if (tl_ApplyingRemoteState || !IsSyncableCommand(name))
			return false;

		auto& inst = GetInstance();

		// Client mode: intercept and forward to server instead of executing local DMA actions
		if (inst.m_ClientState.load() == RemoteClientState::Connected && inst.m_Client.IsConnected())
		{
			const auto now = std::chrono::steady_clock::now();
			bool sendNow = true;

			if (value.is_number_float())
			{
				// Throttle high-frequency slider drags slightly while ensuring final value flushes
				std::lock_guard lock(inst.m_PendingSendMutex);
				auto& entry = inst.m_PendingClientSends[name];
				if (now - entry.lastSent < std::chrono::milliseconds(35))
				{
					entry.value = value;
					entry.dirty = true;
					sendNow = false;
				}
				else
				{
					entry.lastSent = now;
					entry.dirty = false;
				}
			}

			if (sendNow)
			{
				nlohmann::json msg = {
				    {"type", "set_command"},
				    {"password", _RemoteControlPassword.GetString()},
				    {"name", name},
				    {"value", value}};
				inst.m_Client.SendText(msg.dump());
			}

			return true;
		}

		// Server mode: manual change on server -> broadcast to connected clients
		if (inst.m_Server.IsRunning())
		{
			inst.BroadcastCommandUpdate(name, value);
		}

		return false;
	}

	bool RemoteControl::HandleLocalCommandCall(const std::string& name)
	{
		if (tl_ApplyingRemoteState || !IsSyncableCommand(name))
			return false;

		auto& inst = GetInstance();

		// Client mode: forward action command to server
		if (inst.m_ClientState.load() == RemoteClientState::Connected && inst.m_Client.IsConnected())
		{
			nlohmann::json msg = {
			    {"type", "call_command"},
			    {"password", _RemoteControlPassword.GetString()},
			    {"name", name}};
			inst.m_Client.SendText(msg.dump());
			return true;
		}

		return false;
	}
}
