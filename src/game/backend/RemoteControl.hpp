#pragma once
#include "core/network/WebSocket.hpp"
#include "game/backend/DmaSession.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace YimMenu
{
	enum class RemoteClientState
	{
		Disconnected,
		Connecting,
		Connected,
		Error
	};

	struct RemoteDmaStatus
	{
		DmaState State{DmaState::Disconnected};
		std::string StatusMessage{"Waiting for server..."};
		std::uint32_t Pid{0};
		std::string GameVersion;
		std::string OnlineVersion;
		std::uintptr_t PedPtr{0};
		std::uintptr_t VehiclePtr{0};
		std::uint32_t PlayerId{0};
		std::uintptr_t PedFactory{0};
		std::uintptr_t NetworkPlayerMgr{0};
		std::uintptr_t ScriptGlobals{0};
	};

	class RemoteControl
	{
	public:
		static void Init()
		{
			GetInstance().InitImpl();
		}

		static void Shutdown()
		{
			GetInstance().ShutdownImpl();
		}

		static void Tick()
		{
			GetInstance().TickImpl();
		}

		// Share Control (Server)
		static bool IsServerRunning()
		{
			return GetInstance().m_Server.IsRunning();
		}

		static std::uint16_t GetServerPort()
		{
			return GetInstance().m_Server.GetPort();
		}

		static std::size_t GetAuthenticatedClientCount()
		{
			return GetInstance().m_AuthenticatedClientCount.load();
		}

		static std::string GetServerStatusMessage();
		static void RestartServerIfRunning();

		// Remote Control (Client)
		static void ConnectClient()
		{
			GetInstance().ConnectClientImpl();
		}

		static void DisconnectClient()
		{
			GetInstance().DisconnectClientImpl();
		}

		static RemoteClientState GetClientState()
		{
			return GetInstance().m_ClientState.load();
		}

		static bool IsClientConnected()
		{
			return GetInstance().m_ClientState.load() == RemoteClientState::Connected;
		}

		static bool IsClientActiveOrConnecting()
		{
			const auto s = GetInstance().m_ClientState.load();
			return s == RemoteClientState::Connected || s == RemoteClientState::Connecting;
		}

		static int GetPingMs()
		{
			return GetInstance().m_PingMs.load();
		}

		static std::string GetClientStatusMessage();
		static RemoteDmaStatus GetRemoteDmaStatus();

		// Local configuration persistence (Share Control with password, Remote Control without password)
		static bool LoadLocalConfig(const std::filesystem::path& primaryPath, const std::filesystem::path& fallbackPath = {});
		static bool SaveLocalConfig();
		static std::filesystem::path GetLocalConfigPath();

		// Command sync hooks
		static bool IsSyncableCommand(const std::string& name);
		static bool IsApplyingRemoteState();

		// Called by Command subclasses when local state changes.
		// Returns true if RemoteControl intercepted the change (client mode: skip local DMA execution).
		static bool HandleLocalCommandValueChange(const std::string& name, const nlohmann::json& value);

		// Called by Command::Call() for non-Bool action commands (e.g. dmaconnect, dmadisconnect).
		// Returns true if RemoteControl intercepted the call (client mode: skip local execution).
		static bool HandleLocalCommandCall(const std::string& name);

	private:
		RemoteControl() = default;
		~RemoteControl();

		static RemoteControl& GetInstance()
		{
			static RemoteControl instance;
			return instance;
		}

		void InitImpl();
		void ShutdownImpl();
		void TickImpl();

		void StartServerInternal();
		void StopServerInternal();
		void ConnectClientImpl();
		void DisconnectClientImpl();

		struct PersistedConfig
		{
			bool HideConsole{false};
			bool ShareEnabled{false};
			int SharePort{8765};
			std::string SharePassword;
			std::string RemoteIp{"127.0.0.1"};
			int RemotePort{8765};

			bool operator==(const PersistedConfig&) const = default;
		};

		bool LoadLocalConfigImpl(const std::filesystem::path& primaryPath, const std::filesystem::path& fallbackPath);
		bool SaveLocalConfigImpl();
		PersistedConfig CaptureCurrentConfig() const;
		void ApplyLoadedConfig(const nlohmann::json& data);
		void SaveLocalConfigIfChanged();

		// Server network handlers (called on server WS thread)
		void OnServerClientConnected(Net::ClientId clientId);
		void OnServerClientDisconnected(Net::ClientId clientId);
		void OnServerTextMessage(Net::ClientId clientId, const std::string& message);

		// Client network handlers (called on client WS thread)
		void OnClientConnected();
		void OnClientDisconnected(const std::string& reason);
		void OnClientTextMessage(const std::string& message);

		// Main-thread processing
		void ProcessServerPendingMessages();
		void ProcessClientPendingMessages();
		void BroadcastCommandUpdate(const std::string& name, const nlohmann::json& value);
		void BroadcastDmaStatusIfChanged(bool force = false);
		nlohmann::json BuildStateSnapshot();
		nlohmann::json BuildDmaStatusJson();
		void ApplyCommandValueLocally(const std::string& name, const nlohmann::json& value, bool executeLocalSideEffects);
		void ApplyDmaStatusJson(const nlohmann::json& statusJson);
		void SendClientPing();

		static std::int64_t NowSteadyMs();

		Net::WebSocketServer m_Server;
		Net::WebSocketClient m_Client;

		std::atomic<bool> m_Initialized{false};
		std::atomic<std::size_t> m_AuthenticatedClientCount{0};
		std::atomic<RemoteClientState> m_ClientState{RemoteClientState::Disconnected};
		std::atomic<int> m_PingMs{-1};

		mutable std::mutex m_StatusMutex;
		std::string m_ServerStatusMessage{"Stopped"};
		std::string m_ClientStatusMessage{"Disconnected"};
		RemoteDmaStatus m_RemoteDmaStatus{};

		mutable std::mutex m_PasswordMutex;
		std::string m_CachedServerPassword;
		std::string m_CachedClientPassword;
		std::string GetCachedServerPassword() const;
		std::string GetCachedClientPassword() const;
		void RefreshCachedPasswords();

		// Server state
		std::mutex m_ServerClientsMutex;
		std::unordered_set<Net::ClientId> m_AuthenticatedClients;

		struct ServerIncomingMsg
		{
			Net::ClientId clientId;
			std::string payload;
		};
		std::mutex m_ServerIncomingMutex;
		std::deque<ServerIncomingMsg> m_ServerIncoming;

		// Client state
		std::mutex m_ClientIncomingMutex;
		std::deque<std::string> m_ClientIncoming;
		std::atomic<bool> m_ClientAuthReceived{false};

		// Pending throttled outgoing updates from client (e.g. sliders)
		struct PendingClientSend
		{
			nlohmann::json value;
			std::chrono::steady_clock::time_point lastSent{};
			bool dirty{false};
		};
		std::mutex m_PendingSendMutex;
		std::unordered_map<std::string, PendingClientSend> m_PendingClientSends;

		std::chrono::steady_clock::time_point m_LastPingSent{};
		std::chrono::steady_clock::time_point m_LastDmaStatusBroadcast{};
		std::string m_LastDmaStatusSerialized;
		int m_LastServerPort{0};

		mutable std::mutex m_LocalConfigMutex;
		std::filesystem::path m_LocalConfigPath;
		PersistedConfig m_LastSavedConfig{};
		bool m_HasSavedConfigSnapshot{false};
	};
}
