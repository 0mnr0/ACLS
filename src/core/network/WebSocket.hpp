#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace YimMenu::Net
{
	using ClientId = std::uint64_t;

	class WebSocketServer
	{
	public:
		struct Callbacks
		{
			std::function<void(ClientId)> OnClientConnected;
			std::function<void(ClientId)> OnClientDisconnected;
			std::function<void(ClientId, const std::string&)> OnTextMessage;
		};

		WebSocketServer() = default;
		~WebSocketServer();

		WebSocketServer(const WebSocketServer&) = delete;
		WebSocketServer& operator=(const WebSocketServer&) = delete;

		bool Start(std::uint16_t port, Callbacks callbacks);
		void Stop();

		bool IsRunning() const
		{
			return m_Running.load();
		}

		std::uint16_t GetPort() const
		{
			return m_Port.load();
		}

		std::size_t GetClientCount() const
		{
			return m_ClientCount.load();
		}

		std::string GetLastError() const;

		void SendText(ClientId clientId, const std::string& message);
		void BroadcastText(const std::string& message);
		void CloseClient(ClientId clientId);

	private:
		struct ClientConn;

		void RunLoop();
		void SetLastError(std::string err);

		std::atomic<bool> m_Running{false};
		std::atomic<bool> m_StopRequested{false};
		std::atomic<std::uint16_t> m_Port{0};
		std::atomic<std::size_t> m_ClientCount{0};

		std::uintptr_t m_ListenSocket{~static_cast<std::uintptr_t>(0)};
		Callbacks m_Callbacks;
		std::thread m_Thread;

		mutable std::mutex m_ErrorMutex;
		std::string m_LastError;

		struct OutgoingAction
		{
			enum class Kind
			{
				SendOne,
				Broadcast,
				CloseOne
			};
			Kind kind;
			ClientId clientId{0};
			std::string payload;
		};

		std::mutex m_OutgoingMutex;
		std::vector<OutgoingAction> m_OutgoingQueue;
	};

	class WebSocketClient
	{
	public:
		struct Callbacks
		{
			std::function<void()> OnConnected;
			std::function<void(const std::string&)> OnDisconnected;
			std::function<void(const std::string&)> OnTextMessage;
		};

		WebSocketClient() = default;
		~WebSocketClient();

		WebSocketClient(const WebSocketClient&) = delete;
		WebSocketClient& operator=(const WebSocketClient&) = delete;

		void Connect(const std::string& host, std::uint16_t port, Callbacks callbacks);
		void Disconnect();

		bool IsConnected() const
		{
			return m_Connected.load();
		}

		bool IsConnecting() const
		{
			return m_Connecting.load();
		}

		std::string GetLastError() const;

		void SendText(const std::string& message);

	private:
		void RunLoop(std::string host, std::uint16_t port);
		void SetLastError(std::string err);

		std::atomic<bool> m_StopRequested{false};
		std::atomic<bool> m_Connecting{false};
		std::atomic<bool> m_Connected{false};

		Callbacks m_Callbacks;
		std::thread m_Thread;

		mutable std::mutex m_ErrorMutex;
		std::string m_LastError;

		std::mutex m_OutgoingMutex;
		std::vector<std::string> m_OutgoingQueue;
	};
}
