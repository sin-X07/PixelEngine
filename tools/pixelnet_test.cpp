// 纯无头单元测试：验证 PIX-45 PixelNet 网络传输层（ByteStream / ITransport / LoopbackTransport / EnetTransport）
// 零 SDL2 / OpenGL / PixelSim 依赖

#include "Net/ByteStream.hpp"
#include "Net/EnetTransport.hpp"
#include "Net/ITransport.hpp"
#include "Net/LoopbackTransport.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void Check(bool cond, const char* name) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::printf("[FAIL] %s\n", name);
    }
}

template <typename Pred>
bool WaitUntil(PixelNet::ITransport& a, PixelNet::ITransport& b,
               std::vector<PixelNet::NetEvent>& evA,
               std::vector<PixelNet::NetEvent>& evB,
               Pred&& pred, int timeoutMs = 1500) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        a.Flush();
        b.Flush();
        a.Poll(evA, 2);
        b.Poll(evB, 2);
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return pred();
}

template <typename Pred>
bool WaitUntil3(PixelNet::ITransport& srv, PixelNet::ITransport& c1, PixelNet::ITransport& c2,
                std::vector<PixelNet::NetEvent>& evSrv,
                std::vector<PixelNet::NetEvent>& evC1,
                std::vector<PixelNet::NetEvent>& evC2,
                Pred&& pred, int timeoutMs = 2000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        srv.Flush();
        c1.Flush();
        c2.Flush();
        srv.Poll(evSrv, 2);
        c1.Poll(evC1, 1);
        c2.Poll(evC2, 1);
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return pred();
}

void TestByteStreamRoundTripAndSafety() {
    std::printf("\n===== ByteStream 基础读写 / 字节序 / 边界校验 =====\n");

    // 1. 显式小端序逐字节校验
    {
        PixelNet::ByteWriter w;
        w.WriteU16(0x1234u);
        w.WriteU32(0x89ABCDEFu);
        w.WriteU64(0x0102030405060708ull);
        Check(w.Ok() && w.Size() == 14u, "ByteWriter writes expected byte count for fixed widths");
        const auto& b = w.Buffer();
        Check(b[0] == 0x34u && b[1] == 0x12u, "ByteWriter encodes u16 in little-endian");
        Check(b[2] == 0xEFu && b[3] == 0xCDu && b[4] == 0xABu && b[5] == 0x89u,
              "ByteWriter encodes u32 in little-endian");
        Check(b[6] == 0x08u && b[13] == 0x01u, "ByteWriter encodes u64 in little-endian");

        PixelNet::ByteReader r(b);
        Check(r.ReadU16() == 0x1234u && r.ReadU32() == 0x89ABCDEFu &&
                  r.ReadU64() == 0x0102030405060708ull && r.Ok() && r.AtEnd(),
              "ByteReader decodes little-endian fixed widths cleanly");
    }

    // 2. 全类型往返（有符号/无符号/浮点/Bool/VarU32/Bytes/UTF-8 String）
    {
        PixelNet::ByteWriter w;
        w.WriteU8(250u);
        w.WriteI8(-42);
        w.WriteI16(-12345);
        w.WriteI32(-987654321);
        w.WriteI64(-0x123456789ABCLL);
        w.WriteBool(true);
        w.WriteBool(false);
        w.WriteFloat(-13.375f);
        w.WriteVarU32(0u);
        w.WriteVarU32(127u);
        w.WriteVarU32(128u);
        w.WriteVarU32(16384u);
        w.WriteVarU32(0xFFFFFFFFu);
        const std::uint8_t raw[4] = {0xAA, 0xBB, 0xCC, 0xDD};
        w.WriteBytes(raw, 4);
        w.WriteString("PixelEngine 爆破模式");
        Check(w.Ok(), "ByteWriter writes full primitive suite without errors");

        PixelNet::ByteReader r(w.Data(), w.Size());
        const auto u8  = r.ReadU8();
        const auto i8  = r.ReadI8();
        const auto i16 = r.ReadI16();
        const auto i32 = r.ReadI32();
        const auto i64 = r.ReadI64();
        const auto b1  = r.ReadBool();
        const auto b2  = r.ReadBool();
        const auto flt = r.ReadFloat();
        const auto v0  = r.ReadVarU32();
        const auto v1  = r.ReadVarU32();
        const auto v2  = r.ReadVarU32();
        const auto v3  = r.ReadVarU32();
        const auto v4  = r.ReadVarU32();
        std::uint8_t outRaw[4]{};
        const bool bytesOk = r.ReadBytes(outRaw, 4);
        const std::string text = r.ReadString();

        Check(r.Ok() && r.AtEnd(), "ByteReader consumes exact buffer cleanly");
        Check(u8 == 250u && i8 == -42 && i16 == -12345 && i32 == -987654321 &&
                  i64 == -0x123456789ABCLL && b1 && !b2,
              "ByteReader round-trips signed/unsigned/bool values");
        Check(std::abs(flt - (-13.375f)) < 1e-6f, "ByteReader round-trips IEEE754 float");
        Check(v0 == 0u && v1 == 127u && v2 == 128u && v3 == 16384u && v4 == 0xFFFFFFFFu,
              "ByteReader round-trips LEB128 VarU32 edge values");
        Check(bytesOk && std::memcmp(raw, outRaw, 4) == 0 && text == "PixelEngine 爆破模式",
              "ByteReader round-trips raw bytes and UTF-8 strings");
    }

    // 3. 量化与标准 CRC32
    {
        const float angles[] = {-3.14159f, -1.5f, 0.0f, 1.2345f, 3.10f};
        bool angleOk = true;
        for (float a : angles) {
            const auto q = PixelNet::QuantizeAngleU16(a);
            const float d = PixelNet::DequantizeAngleU16(q);
            if (std::abs(d - a) > 0.0002f) angleOk = false;
        }
        Check(angleOk, "QuantizeAngleU16 preserves radian precision within 0.0002 rad");

        const auto qDist = PixelNet::QuantizeRangeU16(750.0f, 0.0f, 3000.0f);
        const float dDist = PixelNet::DequantizeRangeU16(qDist, 0.0f, 3000.0f);
        Check(std::abs(dDist - 750.0f) < 0.05f, "QuantizeRangeU16 preserves range precision");

        const char* checkStr = "123456789";
        Check(PixelNet::ComputeCrc32(checkStr, 9) == 0xCBF43926u,
              "ComputeCrc32 matches standard IEEE 802.3 vector 0xCBF43926");
    }

    // 4. 边界溢出 / 畸形数据防护
    {
        PixelNet::ByteWriter limited(4);
        limited.WriteU32(0x11223344u);
        Check(limited.Ok() && limited.Size() == 4u, "ByteWriter respects exact maxBytes limit");
        limited.WriteU8(0x55u);
        Check(!limited.Ok() && limited.Size() == 4u, "ByteWriter marks !Ok() on overflow without corrupting buffer");

        const std::vector<std::uint8_t> shortBuf = {0x01, 0x02};
        PixelNet::ByteReader shortReader(shortBuf);
        (void)shortReader.ReadU32();
        Check(!shortReader.Ok(), "ByteReader fails cleanly on truncated U32");

        const std::vector<std::uint8_t> badBool = {0x02};
        PixelNet::ByteReader boolReader(badBool);
        (void)boolReader.ReadBool();
        Check(!boolReader.Ok(), "ByteReader rejects non-boolean byte values");

        // 超过 5 字节未结束的 VarU32
        const std::vector<std::uint8_t> badVar = {0x80, 0x80, 0x80, 0x80, 0x80, 0x01};
        PixelNet::ByteReader varReader(badVar);
        (void)varReader.ReadVarU32();
        Check(!varReader.Ok(), "ByteReader rejects overlong VarU32 (>5 bytes)");

        PixelNet::ByteWriter strPacket;
        strPacket.WriteU16(50);
        strPacket.WriteBytes("abcdef", 6);
        PixelNet::ByteReader strReader(strPacket.Buffer());
        (void)strReader.ReadString(16);
        Check(!strReader.Ok(), "ByteReader rejects string exceeding maxLen");
    }
}

void TestLoopbackTransport() {
    std::printf("\n===== LoopbackTransport 双向收发 / 统计 / 断线 =====\n");

    std::unique_ptr<PixelNet::LoopbackTransport> server;
    std::unique_ptr<PixelNet::LoopbackTransport> client;
    PixelNet::LoopbackTransport::CreatePair(server, client, 7);

    Check(server->StartServer(0, 8), "LoopbackTransport starts server with port=0");
    Check(server->IsRunning() && server->IsServer(), "LoopbackTransport reports running server");
    Check(client->Connect("127.0.0.1", 0), "LoopbackTransport client connects to server pair");
    Check(client->IsRunning() && !client->IsServer(), "LoopbackTransport reports running client");

    std::vector<PixelNet::NetEvent> evSrv;
    std::vector<PixelNet::NetEvent> evCli;
    // 验证 Poll 是追加而非覆盖已有元素
    evSrv.push_back(PixelNet::NetEvent{PixelNet::NetEventType::Packet, 999});
    server->Poll(evSrv, 0);
    client->Poll(evCli, 0);

    Check(evSrv.size() == 2 && evSrv[0].peer == 999 &&
              evSrv[1].type == PixelNet::NetEventType::Connected && evSrv[1].peer == 7,
          "LoopbackTransport Poll appends server Connected(peer=7) without clearing existing events");
    Check(evCli.size() == 1 && evCli[0].type == PixelNet::NetEventType::Connected && evCli[0].peer == 1,
          "LoopbackTransport client receives Connected(peer=1)");
    Check(server->ConnectedPeerCount() == 1 && client->ConnectedPeerCount() == 1,
          "LoopbackTransport tracks ConnectedPeerCount == 1");

    evSrv.clear();
    evCli.clear();

    const std::vector<std::uint8_t> c2sReliable = {10, 20, 30, 40};
    const std::vector<std::uint8_t> s2cUnreliable = {99, 88, 77};
    Check(client->Send(1, PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable, c2sReliable),
          "LoopbackTransport client sends reliable packet");
    Check(server->Send(7, PixelNet::Channel::Unreliable, PixelNet::DeliveryMode::Unreliable, s2cUnreliable),
          "LoopbackTransport server sends unreliable packet");

    // 验证 Broadcast(excludePeer=7) 不会发给被排除的 peer
    server->Broadcast(PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable, c2sReliable, 7);

    server->Poll(evSrv, 0);
    client->Poll(evCli, 0);
    Check(evSrv.size() == 1 && evSrv[0].type == PixelNet::NetEventType::Packet &&
              evSrv[0].peer == 7 && evSrv[0].channel == PixelNet::Channel::Reliable &&
              evSrv[0].payload == c2sReliable,
          "LoopbackTransport server receives exact client reliable payload");
    Check(evCli.size() == 1 && evCli[0].type == PixelNet::NetEventType::Packet &&
              evCli[0].channel == PixelNet::Channel::Unreliable &&
              evCli[0].payload == s2cUnreliable,
          "LoopbackTransport client receives exact server unreliable payload (and respects excludePeer)");

    const auto srvStats = server->GetPeerStats(7);
    const auto cliStats = client->GetPeerStats(1);
    Check(srvStats.connected && srvStats.rttMs == 0 && srvStats.packetLoss == 0.0f &&
              srvStats.bytesSent == 3u && srvStats.bytesReceived == 4u &&
              srvStats.packetsSent == 1u && srvStats.packetsReceived == 1u,
          "LoopbackTransport server PeerStats report zero RTT and exact byte/packet counters");
    Check(cliStats.connected && cliStats.bytesSent == 4u && cliStats.bytesReceived == 3u,
          "LoopbackTransport client PeerStats match counters");

    // 断线原因透传与发送拒绝
    evSrv.clear();
    evCli.clear();
    server->Disconnect(7, PixelNet::DisconnectReason::ProtocolMismatch);
    server->Poll(evSrv, 0);
    client->Poll(evCli, 0);
    Check(evSrv.size() == 1 && evSrv[0].type == PixelNet::NetEventType::Disconnected &&
              evSrv[0].reason == PixelNet::DisconnectReason::ProtocolMismatch,
          "LoopbackTransport reports DisconnectReason on server");
    Check(evCli.size() == 1 && evCli[0].type == PixelNet::NetEventType::Disconnected &&
              evCli[0].reason == PixelNet::DisconnectReason::ProtocolMismatch,
          "LoopbackTransport propagates DisconnectReason to client");
    Check(!client->Send(1, PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable, c2sReliable),
          "LoopbackTransport Send returns false after disconnect");

    // 客户端先析构，服务端随后 Shutdown 不崩溃
    client.reset();
    server->Shutdown();
    server.reset();
    Check(true, "LoopbackTransport handles asymmetric teardown safely");
}

void TestEnetTransportLoopbackUdp() {
    std::printf("\n===== EnetTransport 本机 UDP 双客户端连接 / 混流收发 / 踢出 =====\n");

    PixelNet::EnetTransport server;
    Check(server.StartServer(0, 8, PixelNet::kChannelCount),
          "EnetTransport StartServer succeeds on auto-assigned port (port=0)");
    const std::uint16_t port = server.BoundPort();
    Check(port > 0, "EnetTransport BoundPort resolves OS-assigned ephemeral UDP port");

    PixelNet::EnetTransport c1;
    PixelNet::EnetTransport c2;
    Check(c1.Connect("127.0.0.1", port, PixelNet::kChannelCount),
          "EnetTransport client 1 Connect starts");
    Check(c2.Connect("127.0.0.1", port, PixelNet::kChannelCount),
          "EnetTransport client 2 Connect starts");

    std::vector<PixelNet::NetEvent> evSrv;
    std::vector<PixelNet::NetEvent> evC1;
    std::vector<PixelNet::NetEvent> evC2;

    const bool allConnected = WaitUntil3(server, c1, c2, evSrv, evC1, evC2, [&] {
        return server.ConnectedPeerCount() == 2 &&
               c1.ConnectedPeerCount() == 1 &&
               c2.ConnectedPeerCount() == 1;
    });
    Check(allConnected, "EnetTransport completes 2-client handshake over 127.0.0.1");
    if (!allConnected) return;

    PixelNet::PeerId srvPeer1 = PixelNet::kInvalidPeerId;
    PixelNet::PeerId srvPeer2 = PixelNet::kInvalidPeerId;
    for (const auto& ev : evSrv) {
        if (ev.type == PixelNet::NetEventType::Connected) {
            if (srvPeer1 == PixelNet::kInvalidPeerId) srvPeer1 = ev.peer;
            else if (srvPeer2 == PixelNet::kInvalidPeerId) srvPeer2 = ev.peer;
        }
    }
    Check(srvPeer1 != PixelNet::kInvalidPeerId && srvPeer2 != PixelNet::kInvalidPeerId &&
              srvPeer1 != srvPeer2,
          "EnetTransport assigns distinct PeerIds to concurrent clients");

    evSrv.clear();
    evC1.clear();
    evC2.clear();

    // 可靠大包（4096B 跨 UDP MTU）从 C1 -> Server
    std::vector<std::uint8_t> bigPayload(4096);
    for (std::size_t i = 0; i < bigPayload.size(); ++i) {
        bigPayload[i] = static_cast<std::uint8_t>((i * 37u + 11u) & 0xFFu);
    }
    Check(c1.Send(1, PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable, bigPayload),
          "EnetTransport C1 queues 4KB reliable packet");

    // 不可靠小包从 C2 -> Server
    const std::vector<std::uint8_t> smallPayload = {0x5A, 0xC3, 0x01, 0x09};
    Check(c2.Send(1, PixelNet::Channel::Unreliable, PixelNet::DeliveryMode::Unreliable, smallPayload),
          "EnetTransport C2 queues unreliable packet");

    bool gotBig = false;
    bool gotSmall = false;
    PixelNet::PeerId bigSender = PixelNet::kInvalidPeerId;
    const bool srvReceived = WaitUntil3(server, c1, c2, evSrv, evC1, evC2, [&] {
        for (const auto& ev : evSrv) {
            if (ev.type != PixelNet::NetEventType::Packet) continue;
            if (ev.channel == PixelNet::Channel::Reliable && ev.payload == bigPayload) {
                gotBig = true;
                bigSender = ev.peer;
            }
            if (ev.channel == PixelNet::Channel::Unreliable && ev.payload == smallPayload) {
                gotSmall = true;
            }
        }
        return gotBig && gotSmall;
    });
    Check(srvReceived && gotBig && gotSmall,
          "EnetTransport server receives 4KB reliable packet and unreliable packet");

    // 验证 Broadcast(excludePeer = bigSender) 仅送达另一名客户端
    evSrv.clear();
    evC1.clear();
    evC2.clear();
    const PixelNet::PeerId otherPeer = (bigSender == srvPeer1) ? srvPeer2 : srvPeer1;
    const std::vector<std::uint8_t> snapPayload = {0xDE, 0xAD, 0xBE, 0xEF};
    server.Broadcast(PixelNet::Channel::Unreliable, PixelNet::DeliveryMode::Unreliable,
                     snapPayload, bigSender);

    const bool c2GotBroadcast = WaitUntil3(server, c1, c2, evSrv, evC1, evC2, [&] {
        for (const auto& ev : evC2) {
            if (ev.type == PixelNet::NetEventType::Packet && ev.payload == snapPayload) return true;
        }
        return false;
    });
    Check(c2GotBroadcast, "EnetTransport Broadcast delivers snapshot to non-excluded client");

    bool c1GotExcluded = false;
    for (const auto& ev : evC1) {
        if (ev.type == PixelNet::NetEventType::Packet && ev.payload == snapPayload) c1GotExcluded = true;
    }
    Check(!c1GotExcluded, "EnetTransport Broadcast respects excludePeer");

    // 校验统计信息
    const auto c1Stats = c1.GetPeerStats(1);
    const auto srvStats1 = server.GetPeerStats(srvPeer1);
    Check(c1Stats.connected && c1Stats.bytesSent == 4096u && c1Stats.packetsSent == 1u,
          "EnetTransport client PeerStats record reliable bytes and packets");
    Check(srvStats1.connected && srvStats1.bytesReceived > 0 && srvStats1.packetsReceived > 0,
          "EnetTransport server PeerStats record received bytes and packets");

    // 服务端定向踢出 otherPeer（带 DisconnectReason::Kicked），C1 应保持连接
    evSrv.clear();
    evC1.clear();
    evC2.clear();
    server.Disconnect(otherPeer, PixelNet::DisconnectReason::Kicked);
    bool c2Kicked = false;
    bool srvSawOtherDisconnect = false;
    WaitUntil3(server, c1, c2, evSrv, evC1, evC2, [&] {
        for (const auto& ev : evC2) {
            if (ev.type == PixelNet::NetEventType::Disconnected &&
                ev.reason == PixelNet::DisconnectReason::Kicked) {
                c2Kicked = true;
            }
        }
        for (const auto& ev : evSrv) {
            if (ev.type == PixelNet::NetEventType::Disconnected && ev.peer == otherPeer) {
                srvSawOtherDisconnect = true;
            }
        }
        return c2Kicked && srvSawOtherDisconnect && server.ConnectedPeerCount() == 1;
    });
    Check(c2Kicked, "EnetTransport delivers DisconnectReason::Kicked to kicked client");
    Check(srvSawOtherDisconnect && server.ConnectedPeerCount() == 1 && c1.ConnectedPeerCount() == 1,
          "EnetTransport drops kicked peer on server while keeping non-kicked client connected");

    c1.Shutdown();
    c2.Shutdown();
    server.Shutdown();
}

} // namespace

int main() {
    TestByteStreamRoundTripAndSafety();
    TestLoopbackTransport();
    TestEnetTransportLoopbackUdp();

    std::printf("\n===== pixelnet_test: %d passed, %d failed =====\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
