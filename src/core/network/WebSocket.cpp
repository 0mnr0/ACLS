#include "WebSocket.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <deque>
#include <sstream>

namespace YimMenu::Net
{
	namespace
	{
		constexpr const char* k_WsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
		constexpr std::size_t k_MaxPayloadBytes = 4 * 1024 * 1024;
		constexpr std::size_t k_MaxHttpHeaderBytes = 16 * 1024;

		struct WinsockRuntime
		{
			bool ok{false};

			WinsockRuntime()
			{
				WSADATA wsa{};
				ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
			}

			~WinsockRuntime()
			{
				if (ok)
					WSACleanup();
			}

			static bool Ensure()
			{
				static WinsockRuntime runtime;
				return runtime.ok;
			}
		};

		std::string ToLowerAscii(std::string_view sv)
		{
			std::string out;
			out.reserve(sv.size());
			for (char c : sv)
				out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
			return out;
		}

		std::string TrimAscii(std::string_view sv)
		{
			while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
				sv.remove_prefix(1);
			while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
				sv.remove_suffix(1);
			return std::string(sv);
		}

		std::string Base64Encode(const std::uint8_t* data, std::size_t len)
		{
			static constexpr char k_Table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			std::string out;
			out.reserve(((len + 2) / 3) * 4);

			for (std::size_t i = 0; i < len; i += 3)
			{
				const std::uint32_t b0 = data[i];
				const std::uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
				const std::uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
				const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;

				out.push_back(k_Table[(triple >> 18) & 0x3F]);
				out.push_back(k_Table[(triple >> 12) & 0x3F]);
				out.push_back((i + 1 < len) ? k_Table[(triple >> 6) & 0x3F] : '=');
				out.push_back((i + 2 < len) ? k_Table[triple & 0x3F] : '=');
			}
			return out;
		}

		bool GenerateRandomBytes(std::uint8_t* out, std::size_t len)
		{
			return BCryptGenRandom(nullptr, out, static_cast<ULONG>(len), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
		}

		bool Sha1Hash(const std::string& input, std::array<std::uint8_t, 20>& digest)
		{
			BCRYPT_ALG_HANDLE alg = nullptr;
			BCRYPT_HASH_HANDLE hash = nullptr;
			bool success = false;

			if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, 0) == 0)
			{
				if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0)
				{
					if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())), static_cast<ULONG>(input.size()), 0) == 0)
					{
						if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0)
							success = true;
					}
					BCryptDestroyHash(hash);
				}
				BCryptCloseAlgorithmProvider(alg, 0);
			}

			return success;
		}

		std::string ComputeWebSocketAccept(const std::string& clientKey)
		{
			std::array<std::uint8_t, 20> digest{};
			if (!Sha1Hash(clientKey + k_WsGuid, digest))
				return {};
			return Base64Encode(digest.data(), digest.size());
		}

		std::string ExtractHttpHeader(const std::string& headers, std::string_view headerNameLower)
		{
			std::istringstream iss(headers);
			std::string line;
			while (std::getline(iss, line))
			{
				const auto colon = line.find(':');
				if (colon == std::string::npos)
					continue;
				if (ToLowerAscii(std::string_view(line).substr(0, colon)) == headerNameLower)
					return TrimAscii(std::string_view(line).substr(colon + 1));
			}
			return {};
		}

		void ConfigureSocket(SOCKET s)
		{
			u_long nonBlocking = 1;
			ioctlsocket(s, FIONBIO, &nonBlocking);
			int noDelay = 1;
			setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
		}

		std::vector<std::uint8_t> BuildFrame(std::uint8_t opcode, const void* payload, std::size_t len, bool maskPayload)
		{
			std::vector<std::uint8_t> frame;
			frame.reserve(len + 14);

			frame.push_back(static_cast<std::uint8_t>(0x80 | (opcode & 0x0F)));

			const std::uint8_t maskBit = maskPayload ? 0x80 : 0x00;
			if (len <= 125)
			{
				frame.push_back(static_cast<std::uint8_t>(maskBit | len));
			}
			else if (len <= 0xFFFF)
			{
				frame.push_back(static_cast<std::uint8_t>(maskBit | 126));
				frame.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFF));
				frame.push_back(static_cast<std::uint8_t>(len & 0xFF));
			}
			else
			{
				frame.push_back(static_cast<std::uint8_t>(maskBit | 127));
				for (int shift = 56; shift >= 0; shift -= 8)
					frame.push_back(static_cast<std::uint8_t>((static_cast<std::uint64_t>(len) >> shift) & 0xFF));
			}

			std::array<std::uint8_t, 4> maskKey{};
			if (maskPayload)
			{
				GenerateRandomBytes(maskKey.data(), maskKey.size());
				frame.insert(frame.end(), maskKey.begin(), maskKey.end());
			}

			const auto* bytes = static_cast<const std::uint8_t*>(payload);
			const std::size_t payloadStart = frame.size();
			frame.resize(payloadStart + len);
			if (maskPayload)
			{
				for (std::size_t i = 0; i < len; ++i)
					frame[payloadStart + i] = bytes[i] ^ maskKey[i & 3];
			}
			else if (len > 0)
			{
				std::memcpy(frame.data() + payloadStart, bytes, len);
			}

			return frame;
		}

		enum class FrameParseResult
		{
			Incomplete,
			Ok,
			ProtocolError
		};

		struct ParsedFrame
		{
			bool fin{true};
			std::uint8_t opcode{0};
			std::string payload;
		};

		FrameParseResult TryParseFrame(std::vector<std::uint8_t>& buf, bool requireMasked, ParsedFrame& out)
		{
			if (buf.size() < 2)
				return FrameParseResult::Incomplete;

			const std::uint8_t b0 = buf[0];
			const std::uint8_t b1 = buf[1];

			const bool fin = (b0 & 0x80) != 0;
			const std::uint8_t opcode = b0 & 0x0F;
			const bool masked = (b1 & 0x80) != 0;
			std::uint64_t payloadLen = b1 & 0x7F;

			if (requireMasked && !masked)
				return FrameParseResult::ProtocolError;

			std::size_t pos = 2;
			if (payloadLen == 126)
			{
				if (buf.size() < pos + 2)
					return FrameParseResult::Incomplete;
				payloadLen = (static_cast<std::uint64_t>(buf[pos]) << 8) | buf[pos + 1];
				pos += 2;
			}
			else if (payloadLen == 127)
			{
				if (buf.size() < pos + 8)
					return FrameParseResult::Incomplete;
				payloadLen = 0;
				for (int i = 0; i < 8; ++i)
					payloadLen = (payloadLen << 8) | buf[pos + i];
				pos += 8;
			}

			if (payloadLen > k_MaxPayloadBytes)
				return FrameParseResult::ProtocolError;

			std::array<std::uint8_t, 4> maskKey{};
			if (masked)
			{
				if (buf.size() < pos + 4)
					return FrameParseResult::Incomplete;
				std::memcpy(maskKey.data(), buf.data() + pos, 4);
				pos += 4;
			}

			if (buf.size() < pos + payloadLen)
				return FrameParseResult::Incomplete;

			out.fin = fin;
			out.opcode = opcode;
			out.payload.resize(static_cast<std::size_t>(payloadLen));
			for (std::size_t i = 0; i < payloadLen; ++i)
			{
				std::uint8_t c = buf[pos + i];
				if (masked)
					c ^= maskKey[i & 3];
				out.payload[i] = static_cast<char>(c);
			}

			buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(pos + payloadLen));
			return FrameParseResult::Ok;
		}

		bool FlushSendBuffer(SOCKET sock, std::vector<std::uint8_t>& sendBuf)
		{
			while (!sendBuf.empty())
			{
				const int sent = send(sock, reinterpret_cast<const char*>(sendBuf.data()), static_cast<int>(std::min<std::size_t>(sendBuf.size(), 65536)), 0);
				if (sent > 0)
				{
					sendBuf.erase(sendBuf.begin(), sendBuf.begin() + sent);
				}
				else
				{
					const int err = WSAGetLastError();
					if (err == WSAEWOULDBLOCK)
						return true;
					return false;
				}
			}
			return true;
		}
	}

	// =========================================================================
	// WebSocketServer
	// =========================================================================

	struct WebSocketServer::ClientConn
	{
		ClientId id{0};
		SOCKET sock{INVALID_SOCKET};
		bool handshakeDone{false};
		std::vector<std::uint8_t> recvBuf;
		std::vector<std::uint8_t> sendBuf;
		std::string fragBuffer;
		std::uint8_t fragOpcode{0};
		bool closing{false};
	};

	WebSocketServer::~WebSocketServer()
	{
		Stop();
	}

	std::string WebSocketServer::GetLastError() const
	{
		std::lock_guard lock(m_ErrorMutex);
		return m_LastError;
	}

	void WebSocketServer::SetLastError(std::string err)
	{
		std::lock_guard lock(m_ErrorMutex);
		m_LastError = std::move(err);
	}

	bool WebSocketServer::Start(std::uint16_t port, Callbacks callbacks)
	{
		Stop();

		if (!WinsockRuntime::Ensure())
		{
			SetLastError("WSAStartup failed");
			return false;
		}

		SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (listenSock == INVALID_SOCKET)
		{
			SetLastError("Failed to create listening socket (WSA " + std::to_string(WSAGetLastError()) + ")");
			return false;
		}

		int reuse = 1;
		setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_ANY);
		addr.sin_port = htons(port);

		if (bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR)
		{
			const int err = WSAGetLastError();
			closesocket(listenSock);
			SetLastError("Failed to bind port " + std::to_string(port) + " (WSA " + std::to_string(err) + ")");
			return false;
		}

		if (listen(listenSock, SOMAXCONN) == SOCKET_ERROR)
		{
			const int err = WSAGetLastError();
			closesocket(listenSock);
			SetLastError("Failed to listen on port " + std::to_string(port) + " (WSA " + std::to_string(err) + ")");
			return false;
		}

		ConfigureSocket(listenSock);

		m_ListenSocket = static_cast<std::uintptr_t>(listenSock);
		m_Callbacks = std::move(callbacks);
		m_Port.store(port);
		m_ClientCount.store(0);
		m_StopRequested.store(false);
		m_Running.store(true);
		SetLastError("");

		{
			std::lock_guard lock(m_OutgoingMutex);
			m_OutgoingQueue.clear();
		}

		m_Thread = std::thread(&WebSocketServer::RunLoop, this);
		return true;
	}

	void WebSocketServer::Stop()
	{
		m_StopRequested.store(true);
		if (m_Thread.joinable())
			m_Thread.join();

		if (m_ListenSocket != static_cast<std::uintptr_t>(INVALID_SOCKET))
		{
			closesocket(static_cast<SOCKET>(m_ListenSocket));
			m_ListenSocket = static_cast<std::uintptr_t>(INVALID_SOCKET);
		}

		m_Running.store(false);
		m_ClientCount.store(0);
	}

	void WebSocketServer::SendText(ClientId clientId, const std::string& message)
	{
		if (!m_Running.load())
			return;
		std::lock_guard lock(m_OutgoingMutex);
		m_OutgoingQueue.push_back({OutgoingAction::Kind::SendOne, clientId, message});
	}

	void WebSocketServer::BroadcastText(const std::string& message)
	{
		if (!m_Running.load())
			return;
		std::lock_guard lock(m_OutgoingMutex);
		m_OutgoingQueue.push_back({OutgoingAction::Kind::Broadcast, 0, message});
	}

	void WebSocketServer::CloseClient(ClientId clientId)
	{
		if (!m_Running.load())
			return;
		std::lock_guard lock(m_OutgoingMutex);
		m_OutgoingQueue.push_back({OutgoingAction::Kind::CloseOne, clientId, {}});
	}

	void WebSocketServer::RunLoop()
	{
		const SOCKET listenSock = static_cast<SOCKET>(m_ListenSocket);
		std::unordered_map<ClientId, ClientConn> clients;
		ClientId nextClientId = 1;

		auto removeClient = [&](ClientId id) {
			auto it = clients.find(id);
			if (it == clients.end())
				return;
			const bool wasHandshaked = it->second.handshakeDone;
			if (it->second.sock != INVALID_SOCKET)
				closesocket(it->second.sock);
			clients.erase(it);

			std::size_t readyCount = 0;
			for (const auto& [_, c] : clients)
				if (c.handshakeDone)
					++readyCount;
			m_ClientCount.store(readyCount);

			if (wasHandshaked && m_Callbacks.OnClientDisconnected)
				m_Callbacks.OnClientDisconnected(id);
		};

		while (!m_StopRequested.load())
		{
			// 1. Drain outgoing queue
			{
				std::vector<OutgoingAction> actions;
				{
					std::lock_guard lock(m_OutgoingMutex);
					actions.swap(m_OutgoingQueue);
				}

				for (const auto& action : actions)
				{
					if (action.kind == OutgoingAction::Kind::SendOne)
					{
						if (auto it = clients.find(action.clientId); it != clients.end() && it->second.handshakeDone && !it->second.closing)
						{
							auto frame = BuildFrame(0x1, action.payload.data(), action.payload.size(), false);
							it->second.sendBuf.insert(it->second.sendBuf.end(), frame.begin(), frame.end());
						}
					}
					else if (action.kind == OutgoingAction::Kind::Broadcast)
					{
						auto frame = BuildFrame(0x1, action.payload.data(), action.payload.size(), false);
						for (auto& [_, c] : clients)
						{
							if (c.handshakeDone && !c.closing)
								c.sendBuf.insert(c.sendBuf.end(), frame.begin(), frame.end());
						}
					}
					else if (action.kind == OutgoingAction::Kind::CloseOne)
					{
						if (auto it = clients.find(action.clientId); it != clients.end())
						{
							auto closeFrame = BuildFrame(0x8, nullptr, 0, false);
							it->second.sendBuf.insert(it->second.sendBuf.end(), closeFrame.begin(), closeFrame.end());
							it->second.closing = true;
						}
					}
				}
			}

			// 2. Build pollfd list
			std::vector<WSAPOLLFD> fds;
			std::vector<ClientId> fdClientIds;
			fds.reserve(1 + clients.size());
			fdClientIds.reserve(clients.size());

			WSAPOLLFD listenPoll{};
			listenPoll.fd = listenSock;
			listenPoll.events = POLLRDNORM;
			fds.push_back(listenPoll);

			for (const auto& [id, c] : clients)
			{
				WSAPOLLFD pfd{};
				pfd.fd = c.sock;
				pfd.events = POLLRDNORM;
				if (!c.sendBuf.empty())
					pfd.events |= POLLWRNORM;
				fds.push_back(pfd);
				fdClientIds.push_back(id);
			}

			const int ready = WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), 15);
			if (ready == SOCKET_ERROR)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(15));
				continue;
			}

			// 3. Accept new connections
			if (fds[0].revents & POLLRDNORM)
			{
				for (;;)
				{
					SOCKET clientSock = accept(listenSock, nullptr, nullptr);
					if (clientSock == INVALID_SOCKET)
						break;

					ConfigureSocket(clientSock);
					ClientConn conn{};
					conn.id = nextClientId++;
					conn.sock = clientSock;
					clients.emplace(conn.id, std::move(conn));
				}
			}

			// 4. Service clients
			std::vector<ClientId> toRemove;
			for (std::size_t i = 0; i < fdClientIds.size(); ++i)
			{
				const ClientId id = fdClientIds[i];
				const SHORT revents = fds[i + 1].revents;
				auto it = clients.find(id);
				if (it == clients.end())
					continue;
				auto& c = it->second;

				if (revents & (POLLERR | POLLHUP | POLLNVAL))
				{
					toRemove.push_back(id);
					continue;
				}

				if (revents & POLLWRNORM)
				{
					if (!FlushSendBuffer(c.sock, c.sendBuf))
					{
						toRemove.push_back(id);
						continue;
					}
					if (c.closing && c.sendBuf.empty())
					{
						toRemove.push_back(id);
						continue;
					}
				}

				if (revents & POLLRDNORM)
				{
					char temp[8192];
					bool alive = true;
					for (;;)
					{
						const int n = recv(c.sock, temp, sizeof(temp), 0);
						if (n > 0)
						{
							c.recvBuf.insert(c.recvBuf.end(), reinterpret_cast<std::uint8_t*>(temp), reinterpret_cast<std::uint8_t*>(temp) + n);
						}
						else if (n == 0)
						{
							alive = false;
							break;
						}
						else
						{
							const int err = WSAGetLastError();
							if (err != WSAEWOULDBLOCK)
								alive = false;
							break;
						}
					}

					if (!alive)
					{
						toRemove.push_back(id);
						continue;
					}

					if (!c.handshakeDone)
					{
						if (c.recvBuf.size() > k_MaxHttpHeaderBytes)
						{
							toRemove.push_back(id);
							continue;
						}

						std::string req(reinterpret_cast<const char*>(c.recvBuf.data()), c.recvBuf.size());
						const auto headerEnd = req.find("\r\n\r\n");
						if (headerEnd != std::string::npos)
						{
							const std::string headers = req.substr(0, headerEnd);
							c.recvBuf.erase(c.recvBuf.begin(), c.recvBuf.begin() + static_cast<std::ptrdiff_t>(headerEnd + 4));

							const std::string wsKey = ExtractHttpHeader(headers, "sec-websocket-key");
							const std::string acceptKey = wsKey.empty() ? std::string{} : ComputeWebSocketAccept(wsKey);
							if (acceptKey.empty())
							{
								const std::string bad = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n";
								c.sendBuf.insert(c.sendBuf.end(), bad.begin(), bad.end());
								c.closing = true;
							}
							else
							{
								const std::string resp =
								    "HTTP/1.1 101 Switching Protocols\r\n"
								    "Upgrade: websocket\r\n"
								    "Connection: Upgrade\r\n"
								    "Sec-WebSocket-Accept: " + acceptKey + "\r\n\r\n";
								c.sendBuf.insert(c.sendBuf.end(), resp.begin(), resp.end());
								c.handshakeDone = true;

								std::size_t readyCount = 0;
								for (const auto& [_, cl] : clients)
									if (cl.handshakeDone)
										++readyCount;
								m_ClientCount.store(readyCount);

								if (m_Callbacks.OnClientConnected)
									m_Callbacks.OnClientConnected(id);
							}
						}
					}

					if (c.handshakeDone && !c.closing)
					{
						for (;;)
						{
							ParsedFrame frame{};
							const auto res = TryParseFrame(c.recvBuf, true, frame);
							if (res == FrameParseResult::Incomplete)
								break;
							if (res == FrameParseResult::ProtocolError)
							{
								toRemove.push_back(id);
								break;
							}

							if (frame.opcode == 0x8) // Close
							{
								auto closeReply = BuildFrame(0x8, nullptr, 0, false);
								c.sendBuf.insert(c.sendBuf.end(), closeReply.begin(), closeReply.end());
								c.closing = true;
								break;
							}
							else if (frame.opcode == 0x9) // Ping
							{
								auto pong = BuildFrame(0xA, frame.payload.data(), frame.payload.size(), false);
								c.sendBuf.insert(c.sendBuf.end(), pong.begin(), pong.end());
							}
							else if (frame.opcode == 0xA) // Pong
							{
								// Ignore unsolicited pong
							}
							else if (frame.opcode == 0x1 || frame.opcode == 0x2)
							{
								if (frame.fin)
								{
									if (frame.opcode == 0x1 && m_Callbacks.OnTextMessage)
										m_Callbacks.OnTextMessage(id, frame.payload);
								}
								else
								{
									c.fragOpcode = frame.opcode;
									c.fragBuffer = std::move(frame.payload);
								}
							}
							else if (frame.opcode == 0x0) // Continuation
							{
								c.fragBuffer += frame.payload;
								if (c.fragBuffer.size() > k_MaxPayloadBytes)
								{
									toRemove.push_back(id);
									break;
								}
								if (frame.fin)
								{
									if (c.fragOpcode == 0x1 && m_Callbacks.OnTextMessage)
										m_Callbacks.OnTextMessage(id, c.fragBuffer);
									c.fragBuffer.clear();
									c.fragOpcode = 0;
								}
							}
						}
					}
				}

				if (!c.sendBuf.empty())
				{
					if (!FlushSendBuffer(c.sock, c.sendBuf))
					{
						toRemove.push_back(id);
					}
					else if (c.closing && c.sendBuf.empty())
					{
						toRemove.push_back(id);
					}
				}
			}

			for (const ClientId id : toRemove)
				removeClient(id);
		}

		// Close all clients on shutdown
		std::vector<ClientId> remaining;
		remaining.reserve(clients.size());
		for (const auto& [id, _] : clients)
			remaining.push_back(id);
		for (const ClientId id : remaining)
			removeClient(id);

		m_Running.store(false);
		m_ClientCount.store(0);
	}

	// =========================================================================
	// WebSocketClient
	// =========================================================================

	WebSocketClient::~WebSocketClient()
	{
		Disconnect();
	}

	std::string WebSocketClient::GetLastError() const
	{
		std::lock_guard lock(m_ErrorMutex);
		return m_LastError;
	}

	void WebSocketClient::SetLastError(std::string err)
	{
		std::lock_guard lock(m_ErrorMutex);
		m_LastError = std::move(err);
	}

	void WebSocketClient::Connect(const std::string& host, std::uint16_t port, Callbacks callbacks)
	{
		Disconnect();

		m_Callbacks = std::move(callbacks);
		m_StopRequested.store(false);
		m_Connected.store(false);
		m_Connecting.store(true);
		SetLastError("");

		{
			std::lock_guard lock(m_OutgoingMutex);
			m_OutgoingQueue.clear();
		}

		m_Thread = std::thread(&WebSocketClient::RunLoop, this, host, port);
	}

	void WebSocketClient::Disconnect()
	{
		m_StopRequested.store(true);
		if (m_Thread.joinable())
			m_Thread.join();

		m_Connecting.store(false);
		m_Connected.store(false);
	}

	void WebSocketClient::SendText(const std::string& message)
	{
		if (!m_Connected.load())
			return;
		std::lock_guard lock(m_OutgoingMutex);
		m_OutgoingQueue.push_back(message);
	}

	void WebSocketClient::RunLoop(std::string host, std::uint16_t port)
	{
		auto finishWithDisconnect = [&](const std::string& reason) {
			m_Connecting.store(false);
			m_Connected.store(false);
			if (!reason.empty())
				SetLastError(reason);
			if (m_Callbacks.OnDisconnected)
				m_Callbacks.OnDisconnected(reason);
		};

		if (!WinsockRuntime::Ensure())
		{
			finishWithDisconnect("WSAStartup failed");
			return;
		}

		addrinfo hints{};
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_STREAM;
		hints.ai_protocol = IPPROTO_TCP;

		addrinfo* result = nullptr;
		const std::string portStr = std::to_string(port);
		if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &result) != 0 || !result)
		{
			finishWithDisconnect("Failed to resolve host: " + host);
			return;
		}

		SOCKET sock = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
		if (sock == INVALID_SOCKET)
		{
			freeaddrinfo(result);
			finishWithDisconnect("Failed to create socket");
			return;
		}

		ConfigureSocket(sock);

		const int connRes = connect(sock, result->ai_addr, static_cast<int>(result->ai_addrlen));
		freeaddrinfo(result);

		if (connRes == SOCKET_ERROR)
		{
			const int err = WSAGetLastError();
			if (err != WSAEWOULDBLOCK && err != WSAEINPROGRESS)
			{
				closesocket(sock);
				finishWithDisconnect("Connection failed (WSA " + std::to_string(err) + ")");
				return;
			}

			// Wait for non-blocking connect up to 4 seconds
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
			bool connectedTcp = false;
			while (!m_StopRequested.load() && std::chrono::steady_clock::now() < deadline)
			{
				WSAPOLLFD pfd{};
				pfd.fd = sock;
				pfd.events = POLLWRNORM;
				const int r = WSAPoll(&pfd, 1, 50);
				if (r > 0)
				{
					if (pfd.revents & (POLLERR | POLLHUP))
						break;
					if (pfd.revents & POLLWRNORM)
					{
						int sockErr = 0;
						int optLen = sizeof(sockErr);
						getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&sockErr), &optLen);
						if (sockErr == 0)
							connectedTcp = true;
						break;
					}
				}
			}

			if (m_StopRequested.load())
			{
				closesocket(sock);
				finishWithDisconnect("");
				return;
			}

			if (!connectedTcp)
			{
				closesocket(sock);
				finishWithDisconnect("Connection timed out or refused");
				return;
			}
		}

		// Perform WebSocket HTTP Upgrade handshake
		std::array<std::uint8_t, 16> nonce{};
		GenerateRandomBytes(nonce.data(), nonce.size());
		const std::string wsKey = Base64Encode(nonce.data(), nonce.size());
		const std::string expectedAccept = ComputeWebSocketAccept(wsKey);

		const std::string upgradeReq =
		    "GET / HTTP/1.1\r\n"
		    "Host: " + host + ":" + portStr + "\r\n"
		    "Upgrade: websocket\r\n"
		    "Connection: Upgrade\r\n"
		    "Sec-WebSocket-Key: " + wsKey + "\r\n"
		    "Sec-WebSocket-Version: 13\r\n\r\n";

		std::vector<std::uint8_t> sendBuf(upgradeReq.begin(), upgradeReq.end());
		std::vector<std::uint8_t> recvBuf;

		bool handshakeDone = false;
		const auto handshakeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
		while (!m_StopRequested.load() && !handshakeDone && std::chrono::steady_clock::now() < handshakeDeadline)
		{
			if (!sendBuf.empty() && !FlushSendBuffer(sock, sendBuf))
			{
				closesocket(sock);
				finishWithDisconnect("Failed to send WebSocket handshake");
				return;
			}

			WSAPOLLFD pfd{};
			pfd.fd = sock;
			pfd.events = POLLRDNORM | (sendBuf.empty() ? 0 : POLLWRNORM);
			const int r = WSAPoll(&pfd, 1, 25);
			if (r < 0)
				break;
			if (pfd.revents & (POLLERR | POLLHUP))
				break;
			if (pfd.revents & POLLRDNORM)
			{
				char tmp[4096];
				const int n = recv(sock, tmp, sizeof(tmp), 0);
				if (n <= 0)
					break;
				recvBuf.insert(recvBuf.end(), reinterpret_cast<std::uint8_t*>(tmp), reinterpret_cast<std::uint8_t*>(tmp) + n);
				if (recvBuf.size() > k_MaxHttpHeaderBytes)
					break;

				std::string resp(reinterpret_cast<const char*>(recvBuf.data()), recvBuf.size());
				const auto headerEnd = resp.find("\r\n\r\n");
				if (headerEnd != std::string::npos)
				{
					const std::string headers = resp.substr(0, headerEnd);
					recvBuf.erase(recvBuf.begin(), recvBuf.begin() + static_cast<std::ptrdiff_t>(headerEnd + 4));

					const std::string accept = ExtractHttpHeader(headers, "sec-websocket-accept");
					if (headers.find("101") != std::string::npos && accept == expectedAccept)
						handshakeDone = true;
					break;
				}
			}
		}

		if (m_StopRequested.load())
		{
			closesocket(sock);
			finishWithDisconnect("");
			return;
		}

		if (!handshakeDone)
		{
			closesocket(sock);
			finishWithDisconnect("WebSocket handshake failed");
			return;
		}

		m_Connecting.store(false);
		m_Connected.store(true);
		if (m_Callbacks.OnConnected)
			m_Callbacks.OnConnected();

		std::string fragBuffer;
		std::uint8_t fragOpcode = 0;
		std::string disconnectReason;

		while (!m_StopRequested.load())
		{
			// Drain outgoing text frames
			{
				std::vector<std::string> messages;
				{
					std::lock_guard lock(m_OutgoingMutex);
					messages.swap(m_OutgoingQueue);
				}
				for (const auto& msg : messages)
				{
					auto frame = BuildFrame(0x1, msg.data(), msg.size(), true);
					sendBuf.insert(sendBuf.end(), frame.begin(), frame.end());
				}
			}

			if (!sendBuf.empty() && !FlushSendBuffer(sock, sendBuf))
			{
				disconnectReason = "Connection lost while sending";
				break;
			}

			WSAPOLLFD pfd{};
			pfd.fd = sock;
			pfd.events = POLLRDNORM | (sendBuf.empty() ? 0 : POLLWRNORM);
			const int r = WSAPoll(&pfd, 1, 15);
			if (r == SOCKET_ERROR)
			{
				disconnectReason = "Socket poll error";
				break;
			}

			if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
			{
				disconnectReason = "Server closed connection";
				break;
			}

			if (pfd.revents & POLLWRNORM)
			{
				if (!FlushSendBuffer(sock, sendBuf))
				{
					disconnectReason = "Connection lost";
					break;
				}
			}

			if (pfd.revents & POLLRDNORM)
			{
				char tmp[8192];
				bool alive = true;
				for (;;)
				{
					const int n = recv(sock, tmp, sizeof(tmp), 0);
					if (n > 0)
					{
						recvBuf.insert(recvBuf.end(), reinterpret_cast<std::uint8_t*>(tmp), reinterpret_cast<std::uint8_t*>(tmp) + n);
					}
					else if (n == 0)
					{
						alive = false;
						disconnectReason = "Server closed connection";
						break;
					}
					else
					{
						const int err = WSAGetLastError();
						if (err != WSAEWOULDBLOCK)
						{
							alive = false;
							disconnectReason = "Connection lost (WSA " + std::to_string(err) + ")";
						}
						break;
					}
				}

				if (!alive)
					break;

				bool fatal = false;
				for (;;)
				{
					ParsedFrame frame{};
					const auto res = TryParseFrame(recvBuf, false, frame);
					if (res == FrameParseResult::Incomplete)
						break;
					if (res == FrameParseResult::ProtocolError)
					{
						disconnectReason = "WebSocket protocol error";
						fatal = true;
						break;
					}

					if (frame.opcode == 0x8) // Close
					{
						disconnectReason = "Server closed connection";
						fatal = true;
						break;
					}
					else if (frame.opcode == 0x9) // Ping
					{
						auto pong = BuildFrame(0xA, frame.payload.data(), frame.payload.size(), true);
						sendBuf.insert(sendBuf.end(), pong.begin(), pong.end());
					}
					else if (frame.opcode == 0xA) // Pong
					{
					}
					else if (frame.opcode == 0x1 || frame.opcode == 0x2)
					{
						if (frame.fin)
						{
							if (frame.opcode == 0x1 && m_Callbacks.OnTextMessage)
								m_Callbacks.OnTextMessage(frame.payload);
						}
						else
						{
							fragOpcode = frame.opcode;
							fragBuffer = std::move(frame.payload);
						}
					}
					else if (frame.opcode == 0x0)
					{
						fragBuffer += frame.payload;
						if (fragBuffer.size() > k_MaxPayloadBytes)
						{
							disconnectReason = "Frame too large";
							fatal = true;
							break;
						}
						if (frame.fin)
						{
							if (fragOpcode == 0x1 && m_Callbacks.OnTextMessage)
								m_Callbacks.OnTextMessage(fragBuffer);
							fragBuffer.clear();
							fragOpcode = 0;
						}
					}
				}

				if (fatal)
					break;
			}
		}

		if (m_StopRequested.load())
		{
			auto closeFrame = BuildFrame(0x8, nullptr, 0, true);
			sendBuf.insert(sendBuf.end(), closeFrame.begin(), closeFrame.end());
			FlushSendBuffer(sock, sendBuf);
			disconnectReason.clear();
		}

		closesocket(sock);
		finishWithDisconnect(disconnectReason);
	}
}
