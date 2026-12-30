#include "core/communication/communication.hpp"

#include "core/diagnostics/health.hpp"
#include "core/diagnostics/log.hpp"
#include "core/diagnostics/secure_file.hpp"
#include "core/emulator/emu_threads.hpp"
#include "core/globals.hpp"
#include "core/module_info.hpp"
#include "core/scheduler/scheduler.hpp"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <random>
#include <thread>

namespace
{
// 32 hex characters, written next to the crash logs so only this user's tools
// can find it. The console/libcurl path is deliberately not used.
constexpr size_t kTokenBytes = 32;
constexpr uint32_t kMaxPayloadBytes = 8u * 1024u * 1024u;
constexpr DWORD kClientTimeoutMs = 3000;
constexpr int kMaxConcurrentConnections = 16;

std::string g_token;
std::atomic<int> g_activeConnections{0};

std::string GenerateToken()
{
    static const char* const hex = "0123456789abcdef";
    std::random_device device;
    std::string token;
    token.reserve(kTokenBytes);
    for (size_t index = 0; index < kTokenBytes; ++index)
        token += hex[device() & 0xF];
    return token;
}

void WriteTokenFile(const std::string& token)
{
    wchar_t appdata[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", appdata, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;

    const std::filesystem::path path = std::filesystem::path(appdata) / L"Forma" / L"port.token";
    if (!SecureFile::WritePrivateFileAtomic(path, token))
        LOGF("Communication", "Could not write token file");
}

bool TokenMatches(const char* received, const std::string& expected)
{
    if (expected.size() != kTokenBytes)
        return false;

    unsigned char difference = 0;
    for (size_t index = 0; index < kTokenBytes; ++index)
        difference |= static_cast<unsigned char>(received[index]) ^ static_cast<unsigned char>(expected[index]);
    return difference == 0;
}

bool ReadExactSocket(SOCKET Socket, void* Buffer, size_t Size)
{
    size_t Total = 0;
    char* Out = static_cast<char*>(Buffer);
    while (Total < Size)
    {
        int Received = recv(Socket, Out + Total, static_cast<int>(Size - Total), 0);
        if (Received <= 0)
            return false;

        Total += static_cast<size_t>(Received);
    }

    return true;
}

SOCKET CreateListenerSocket(std::string& outError)
{
    addrinfo hints{};
    addrinfo* result = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;

    if (getaddrinfo(ModuleInfo::CommHost, ModuleInfo::CommPort, &hints, &result) != 0)
    {
        outError = "getaddrinfo failed";
        return INVALID_SOCKET;
    }

    SOCKET listenSocket = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
    if (listenSocket == INVALID_SOCKET)
    {
        outError = "socket creation failed";
        freeaddrinfo(result);
        return INVALID_SOCKET;
    }

    // No SO_REUSEADDR: it would let another local process take the port first
    // and speak for the module.
    if (bind(listenSocket, result->ai_addr, static_cast<int>(result->ai_addrlen)) == SOCKET_ERROR)
    {
        char detail[96]{};
        snprintf(detail, sizeof(detail), "bind failed (WSA %d)", WSAGetLastError());
        outError = detail;
        closesocket(listenSocket);
        freeaddrinfo(result);
        return INVALID_SOCKET;
    }

    freeaddrinfo(result);
    if (listen(listenSocket, SOMAXCONN) == SOCKET_ERROR)
    {
        char detail[96]{};
        snprintf(detail, sizeof(detail), "listen failed (WSA %d)", WSAGetLastError());
        outError = detail;
        closesocket(listenSocket);
        return INVALID_SOCKET;
    }

    return listenSocket;
}

void HandleClientConnection(SOCKET client, std::string token)
{
    struct ConnectionGuard
    {
        SOCKET socket;
        ~ConnectionGuard()
        {
            closesocket(socket);
            g_activeConnections.fetch_sub(1, std::memory_order_relaxed);
        }
    } guard{client};

    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&kClientTimeoutMs),
               sizeof(kClientTimeoutMs));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&kClientTimeoutMs),
               sizeof(kClientTimeoutMs));

    char receivedToken[kTokenBytes]{};
    if (!ReadExactSocket(client, receivedToken, sizeof(receivedToken)) || !TokenMatches(receivedToken, token))
    {
        LOGF("Communication", "Rejected connection with a bad token");
        return;
    }

    uint32_t netLen = 0;
    if (!ReadExactSocket(client, &netLen, sizeof(netLen)))
        return;

    const uint32_t scriptLen = ntohl(netLen);
    if (scriptLen == 0 || scriptLen > kMaxPayloadBytes)
    {
        LOGF("Communication", "Rejected script payload of %u bytes", static_cast<unsigned>(scriptLen));
        return;
    }

    std::vector<char> buffer(scriptLen);
    if (!ReadExactSocket(client, buffer.data(), scriptLen))
        return;

    task_scheduler::RequestExecution(std::string(buffer.data(), buffer.size()));
}

void TcpServer()
{
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        Health::SetComponent("Communication", false, "WSAStartup failed");
        return;
    }

    std::string error;
    SOCKET listenSocket = CreateListenerSocket(error);
    if (listenSocket == INVALID_SOCKET)
    {
        LOGF("Communication", "TCP listener unavailable: %s (legacy server disabled)", error.c_str());
        Health::SetComponent("Communication", false, error);
        WSACleanup();
        return;
    }

    // Only publish the legacy shared token after this instance owns the fixed
    // port. A second injected client fails the bind above and must never
    // overwrite the first client's token; it is reachable through its
    // per-instance control channel registered by Instances::Initialize().
    g_token = GenerateToken();
    WriteTokenFile(g_token);
    Health::SetComponent("Communication", true, "listening on 127.0.0.1:6969");
    LOGF("Communication", "Listening on %s:%s", ModuleInfo::CommHost, ModuleInfo::CommPort);

    while (true)
    {
        Health::Heartbeat("Communication");

        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(listenSocket, &readSet);
        timeval timeout{};
        timeout.tv_sec = 0;
        timeout.tv_usec = 500 * 1000;
        const int ready = select(0, &readSet, nullptr, nullptr, &timeout);
        if (ready == SOCKET_ERROR)
        {
            const int errorCode = WSAGetLastError();
            if (errorCode == WSAEINTR)
                continue;
            LOGF("Communication", "select failed (WSA %d); recreating listener", errorCode);
            closesocket(listenSocket);
            listenSocket = INVALID_SOCKET;
        }
        else if (ready == 0)
        {
            continue;
        }

        if (listenSocket == INVALID_SOCKET)
        {
            Sleep(1000);
            listenSocket = CreateListenerSocket(error);
            if (listenSocket == INVALID_SOCKET)
            {
                Health::SetComponent("Communication", false, "listener recreate failed: " + error);
                continue;
            }
            Health::SetComponent("Communication", true, "listening on 127.0.0.1:6969");
            LOGF("Communication", "Listener recreated on %s:%s", ModuleInfo::CommHost, ModuleInfo::CommPort);
            continue;
        }

        SOCKET client = accept(listenSocket, nullptr, nullptr);
        if (client == INVALID_SOCKET)
        {
            const int errorCode = WSAGetLastError();
            if (errorCode == WSAENOTSOCK || errorCode == WSAEINVAL || errorCode == WSAEBADF)
            {
                closesocket(listenSocket);
                listenSocket = INVALID_SOCKET;
            }
            else
            {
                Sleep(50);
            }
            continue;
        }

        if (g_activeConnections.fetch_add(1, std::memory_order_relaxed) >= kMaxConcurrentConnections)
        {
            g_activeConnections.fetch_sub(1, std::memory_order_relaxed);
            closesocket(client);
            continue;
        }

        const std::string token = g_token;
        try
        {
            EmuThreads::Spawn(HandleClientConnection, client, token).detach();
        }
        catch (...)
        {
            g_activeConnections.fetch_sub(1, std::memory_order_relaxed);
            closesocket(client);
        }
    }
}
} // namespace

void Communication::Initialize()
{
    EmuThreads::Spawn(TcpServer).detach();
}
