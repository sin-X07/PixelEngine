#include "LanDiscovery.hpp"
#include "ByteStream.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace PixelNet {

namespace {

constexpr std::uint32_t kLanMagic = 0x50584C4Eu; // "PXLN"
constexpr std::uint8_t  kKindProbe  = 1;
constexpr std::uint8_t  kKindBeacon = 2;

#ifdef _WIN32
using NativeSocket = SOCKET;
inline NativeSocket ToNativeSocket(std::intptr_t s) { return static_cast<SOCKET>(s); }
#else
using NativeSocket = int;
inline NativeSocket ToNativeSocket(std::intptr_t s) { return static_cast<int>(s); }
#endif

void EnsureSocketRuntime() {
#ifdef _WIN32
    static std::once_flag wsaOnce;
    std::call_once(wsaOnce, []() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
#endif
}

void CloseSocketHandle(std::intptr_t& sock) {
    if (sock < 0) return;
#ifdef _WIN32
    closesocket(static_cast<SOCKET>(sock));
#else
    close(static_cast<int>(sock));
#endif
    sock = -1;
}

bool SetNonBlocking(std::intptr_t sock) {
#ifdef _WIN32
    u_long mode = 1;
    return ioctlsocket(static_cast<SOCKET>(sock), FIONBIO, &mode) == 0;
#else
    const int flags = fcntl(static_cast<int>(sock), F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(static_cast<int>(sock), F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

std::vector<std::uint8_t> EncodeProbe(std::uint32_t clientTimestampMs) {
    ByteWriter w(32);
    w.WriteU32(kLanMagic);
    w.WriteU8(kKindProbe);
    w.WriteU32(clientTimestampMs);
    return w.TakeBuffer();
}

std::vector<std::uint8_t> EncodeBeacon(const LanRoomInfo& room, std::uint32_t echoTimestampMs) {
    ByteWriter w(256);
    w.WriteU32(kLanMagic);
    w.WriteU8(kKindBeacon);
    w.WriteU32(echoTimestampMs);
    w.WriteU16(room.gamePort);
    w.WriteU8(room.humanCount);
    w.WriteU8(room.maxPlayers);
    std::uint8_t flags = 0;
    if (room.botFill) flags |= 1u << 0;
    if (room.useLlmCoach) flags |= 1u << 1;
    if (room.inLobby) flags |= 1u << 2;
    w.WriteU8(flags);
    w.WriteU8(room.botCount);
    w.WriteU8(room.botDifficulty);
    w.WriteString(room.roomName, 64);
    w.WriteString(room.mapId, 48);
    return w.TakeBuffer();
}

bool DecodeBeacon(const std::uint8_t* data, std::size_t size,
                  LanRoomInfo& out, std::uint32_t& outEchoTs) {
    ByteReader r(data, size);
    if (r.ReadU32() != kLanMagic) return false;
    if (r.ReadU8() != kKindBeacon) return false;
    outEchoTs = r.ReadU32();
    out.gamePort = r.ReadU16();
    out.humanCount = r.ReadU8();
    out.maxPlayers = r.ReadU8();
    const std::uint8_t flags = r.ReadU8();
    out.botFill = (flags & (1u << 0)) != 0;
    out.useLlmCoach = (flags & (1u << 1)) != 0;
    out.inLobby = (flags & (1u << 2)) != 0;
    out.botCount = r.ReadU8();
    out.botDifficulty = r.ReadU8();
    out.roomName = r.ReadString(64);
    out.mapId = r.ReadString(48);
    return r.Ok();
}

std::string FormatIpv4(const sockaddr_in& addr) {
    char buf[INET_ADDRSTRLEN] = {};
#ifdef _WIN32
    if (InetNtopA(AF_INET, const_cast<in_addr*>(&addr.sin_addr), buf, sizeof(buf))) {
        return buf;
    }
#else
    if (inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf))) {
        return buf;
    }
#endif
    return "127.0.0.1";
}

} // namespace

LanBeaconAdvertiser::~LanBeaconAdvertiser() {
    Stop();
}

bool LanBeaconAdvertiser::Start(std::uint16_t discoveryPort) {
    Stop();
    EnsureSocketRuntime();

    const std::intptr_t s = static_cast<std::intptr_t>(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (s < 0) return false;

    int yes = 1;
    setsockopt(ToNativeSocket(s), SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&yes), sizeof(yes));
    setsockopt(ToNativeSocket(s), SOL_SOCKET, SO_BROADCAST,
               reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    bindAddr.sin_port = htons(discoveryPort);
    if (bind(ToNativeSocket(s), reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)) != 0) {
        // 端口被本机另一实例占用时，退回临时端口仅做主动广播
        bindAddr.sin_port = 0;
        if (bind(ToNativeSocket(s), reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)) != 0) {
            std::intptr_t tmp = s;
            CloseSocketHandle(tmp);
            return false;
        }
    }
    SetNonBlocking(s);

    sock_ = s;
    discoveryPort_ = discoveryPort;
    lastBroadcastSec_ = -10.0;
    running_ = true;
    return true;
}

void LanBeaconAdvertiser::Stop() {
    CloseSocketHandle(sock_);
    running_ = false;
}

void LanBeaconAdvertiser::PollAndBroadcast(double nowSec, const LanRoomInfo& room) {
    if (!running_ || sock_ < 0) return;

    // 1. 响应局域网客户端单播探测包
    std::uint8_t buf[256];
    for (int iter = 0; iter < 16; ++iter) {
        sockaddr_in from{};
#ifdef _WIN32
        int fromLen = sizeof(from);
        const int n = recvfrom(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(buf),
                               sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
#else
        socklen_t fromLen = sizeof(from);
        const ssize_t n = recvfrom(static_cast<int>(sock_), buf, sizeof(buf), 0,
                                   reinterpret_cast<sockaddr*>(&from), &fromLen);
#endif
        if (n <= 0) break;
        ByteReader r(buf, static_cast<std::size_t>(n));
        if (r.ReadU32() == kLanMagic && r.ReadU8() == kKindProbe) {
            const std::uint32_t echoTs = r.ReadU32();
            if (r.Ok()) {
                const auto reply = EncodeBeacon(room, echoTs);
                sendto(ToNativeSocket(sock_), reinterpret_cast<const char*>(reply.data()),
                       static_cast<int>(reply.size()), 0,
                       reinterpret_cast<const sockaddr*>(&from), sizeof(from));
            }
        }
    }

    // 2. 每 1.0 秒向局域网广播房间信标
    if ((nowSec - lastBroadcastSec_) >= 1.0) {
        const auto pkt = EncodeBeacon(room, 0);
        sockaddr_in bcast{};
        bcast.sin_family = AF_INET;
        bcast.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        bcast.sin_port = htons(discoveryPort_);
        sendto(ToNativeSocket(sock_), reinterpret_cast<const char*>(pkt.data()),
               static_cast<int>(pkt.size()), 0,
               reinterpret_cast<const sockaddr*>(&bcast), sizeof(bcast));
        // 同机回环兜底，确保本机双开时也能立即在房间列表中发现房主
        bcast.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sendto(ToNativeSocket(sock_), reinterpret_cast<const char*>(pkt.data()),
               static_cast<int>(pkt.size()), 0,
               reinterpret_cast<const sockaddr*>(&bcast), sizeof(bcast));
        lastBroadcastSec_ = nowSec;
    }
}

LanRoomBrowser::~LanRoomBrowser() {
    Stop();
}

bool LanRoomBrowser::Start(std::uint16_t discoveryPort) {
    Stop();
    EnsureSocketRuntime();

    const std::intptr_t s = static_cast<std::intptr_t>(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (s < 0) return false;

    int yes = 1;
    setsockopt(ToNativeSocket(s), SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&yes), sizeof(yes));
    setsockopt(ToNativeSocket(s), SOL_SOCKET, SO_BROADCAST,
               reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    bindAddr.sin_port = 0; // 浏览器使用临时端口避免和同机房主冲突
    if (bind(ToNativeSocket(s), reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)) != 0) {
        std::intptr_t tmp = s;
        CloseSocketHandle(tmp);
        return false;
    }
    SetNonBlocking(s);

    sock_ = s;
    discoveryPort_ = discoveryPort;
    lastProbeSec_ = -10.0;
    running_ = true;
    return true;
}

void LanRoomBrowser::Stop() {
    CloseSocketHandle(sock_);
    running_ = false;
    rooms_.clear();
}

void LanRoomBrowser::SendProbe(double nowSec) {
    if (!running_ || sock_ < 0) return;
    const std::uint32_t tsMs = static_cast<std::uint32_t>(std::max<double>(0.0, nowSec * 1000.0));
    const auto probe = EncodeProbe(tsMs);

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(discoveryPort_);

    dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    sendto(ToNativeSocket(sock_), reinterpret_cast<const char*>(probe.data()),
           static_cast<int>(probe.size()), 0,
           reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));

    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(ToNativeSocket(sock_), reinterpret_cast<const char*>(probe.data()),
           static_cast<int>(probe.size()), 0,
           reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));

    lastProbeSec_ = nowSec;
}

void LanRoomBrowser::Poll(double nowSec) {
    if (!running_ || sock_ < 0) return;

    if ((nowSec - lastProbeSec_) >= 2.0) {
        SendProbe(nowSec);
    }

    const std::uint32_t nowMs = static_cast<std::uint32_t>(std::max<double>(0.0, nowSec * 1000.0));
    std::uint8_t buf[512];
    for (int iter = 0; iter < 32; ++iter) {
        sockaddr_in from{};
#ifdef _WIN32
        int fromLen = sizeof(from);
        const int n = recvfrom(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(buf),
                               sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
#else
        socklen_t fromLen = sizeof(from);
        const ssize_t n = recvfrom(static_cast<int>(sock_), buf, sizeof(buf), 0,
                                   reinterpret_cast<sockaddr*>(&from), &fromLen);
#endif
        if (n <= 0) break;

        LanRoomInfo info;
        std::uint32_t echoTs = 0;
        if (!DecodeBeacon(buf, static_cast<std::size_t>(n), info, echoTs)) continue;
        info.hostIp = FormatIpv4(from);
        info.lastSeenSec = nowSec;
        if (echoTs > 0 && nowMs >= echoTs) {
            info.pingMs = static_cast<std::uint16_t>(std::min<std::uint32_t>(nowMs - echoTs, 999u));
        } else {
            info.pingMs = 1;
        }

        auto it = std::find_if(rooms_.begin(), rooms_.end(), [&](const LanRoomInfo& r) {
            return r.hostIp == info.hostIp && r.gamePort == info.gamePort;
        });
        if (it != rooms_.end()) {
            *it = std::move(info);
        } else if (rooms_.size() < 64u) {
            rooms_.push_back(std::move(info));
        }
    }

    rooms_.erase(std::remove_if(rooms_.begin(), rooms_.end(),
                                [&](const LanRoomInfo& r) { return (nowSec - r.lastSeenSec) > 5.0; }),
                 rooms_.end());
}

} // namespace PixelNet
