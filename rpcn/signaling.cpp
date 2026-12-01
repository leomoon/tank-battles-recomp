#include "signaling.h"
#include "external/ps3recomp/libs/network/np_peer_transport.h"
#include "matching_data.h"
#include "peer_queue.h"
#include "peer_udp.h"
#include "ppu_recomp.h"
#include "ps3emu/nid.h"
#include "relay_transport.h"
#include "stubs.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>

extern "C" int np_is_initialized();
extern "C" int32_t cellSysutilQueueGuestCallbackArgs(uint32_t, const uint64_t *);
namespace tb::rpcn {
namespace {
constexpr uint32_t not_initialized = 0x8002a801, bad_context = 0x8002a805;
constexpr uint32_t bad_connection = 0x8002a80e, unreachable = 0x8002a80f, invalid_argument = 0x8002a815;
constexpr uint32_t own_np_id = 0x8002a816, too_many_connections = 0x8002a817;
// Match the reference signaling API's nominal rate for a verified peer.
// The control handshake checks reachability and does not measure throughput.
constexpr uint32_t nominal_bandwidth_bps = 100'000'000;
struct Handler {
    uint32_t opd = 0, arg = 0;
};
struct Context {
    Handler handler, extended;
};
struct Connection {
    uint32_t context;
    std::string peer;
    std::future<Reply> endpoint;
    PeerAddress address;
    uint32_t status = 1, latency = 0;
    bool probing = false;
    PeerAddress direct_address{};
    std::chrono::steady_clock::time_point recovery{};
    std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now(), retry{};
};
struct Callback {
    uint32_t context, opd;
    std::array<uint64_t, 8> args;
};
std::mutex lock;
std::map<uint32_t, Context> contexts;
std::map<uint32_t, Connection> connections;
std::vector<Callback> callbacks;
std::unique_ptr<PeerUdp> udp;
uint32_t next_context = 1, next_connection = 1;
std::unique_ptr<PeerUdp> make_peer_udp(const Status &identity) {
    const auto host = identity.peer_host.empty() ? identity.endpoint.substr(0, identity.endpoint.rfind(':'))
                                                 : identity.peer_host;
    // Discovery is optional for relay sessions, including an IPv6-only RPCN control path.
    const uint16_t discovery = identity.relay_capabilities && host.find(':') != std::string::npos ? 0 : 3657;
    const char *bind_ip = std::getenv("TB_RPCN_PEER_BIND_IP");
    return std::make_unique<PeerUdp>(identity.npid, identity.user_id, host, discovery,
                                     bind_ip ? bind_ip : "0.0.0.0");
}

void event(uint32_t id, Connection &connection, uint32_t code, uint32_t error = 0) {
    const auto ctx = contexts.find(connection.context);
    if (ctx == contexts.end())
        return;
    const std::array handlers{ctx->second.handler, ctx->second.extended};
    for (unsigned i = code >= 10 ? 1 : 0; i < handlers.size(); ++i) {
        const auto h = handlers[i];
        if (h.opd)
            callbacks.push_back({connection.context, h.opd, {connection.context, id, code, error, h.arg}});
    }
    fprintf(stderr, "[rpcn-signaling] context=%u connection=%u peer=%s event=%u error=0x%08x\n",
            connection.context, id, connection.peer.c_str(), code, error);
}

enum class Op { create, destroy, extended, activate, deactivate, status, info, lookup };
uint32_t execute(Op op, ppu_context &c) {
    if (!np_is_initialized())
        return not_initialized;
    const uint32_t a = c.gpr[3], b = c.gpr[4], out = c.gpr[5];
    if (op == Op::create) {
        if (!guest_range(a, 36) || !guest_range(c.gpr[6], 4) || (b && !guest_range(b, 8)))
            return invalid_argument;
        if (contexts.size() >= 8)
            return 0x8002a812;
        const auto identity = status();
        if (identity.state != State::online)
            return unreachable;
        if (!udp) {
            try {
                udp = make_peer_udp(identity);
            } catch (const std::exception &error) {
                fprintf(stderr, "[rpcn-signaling] %s\n", error.what());
                return unreachable;
            }
        }
        const auto id = next_context++;
        contexts.emplace(id, Context{{b, out}, {}});
        vm_write32(c.gpr[6], id);
        return 0;
    }
    const auto ctx = contexts.find(a);
    if (ctx == contexts.end())
        return bad_context;
    if (op == Op::destroy) {
        for (auto it = connections.begin(); it != connections.end();) {
            if (it->second.context == a) {
                const auto peer = it->second.peer;
                it = connections.erase(it);
                if (udp && std::none_of(connections.begin(), connections.end(),
                                        [&](const auto &item) { return item.second.peer == peer; })) {
                    udp->deactivate(peer);
                    relay_suspend_peer(peer);
                }
            } else
                ++it;
        }
        std::erase_if(callbacks, [=](const auto &item) { return item.context == a; });
        contexts.erase(ctx);
        if (contexts.empty())
            udp.reset();
        return 0;
    }
    if (op == Op::extended) {
        if (b && !guest_range(b, 8))
            return invalid_argument;
        ctx->second.extended = {b, out};
        return 0;
    }
    if (op == Op::activate || op == Op::lookup) {
        if (op == Op::activate && callbacks.size() >= 128)
            return 0x8002a812;
        if (op == Op::activate && (!udp || !udp->usable())) {
            const auto identity = status();
            if (identity.state != State::online)
                return unreachable;
            try {
                udp = make_peer_udp(identity);
            } catch (const std::exception &error) {
                fprintf(stderr, "[rpcn-signaling] %s\n", error.what());
                return unreachable;
            }
        }
        if (!guest_range(b, 36) || !guest_range(out, 4))
            return invalid_argument;
        std::string name;
        for (unsigned i = 0; i < 16; ++i) {
            const char byte = vm_read8(b + i);
            if (!byte)
                break;
            name.push_back(byte);
        }
        if (name.empty())
            return invalid_argument;
        if (name == status().npid)
            return own_np_id;
        for (auto it = connections.begin(); it != connections.end(); ++it) {
            if (it->second.context != a || it->second.peer != name)
                continue;
            if (it->second.status) {
                vm_write32(out, it->first);
                return 0;
            }
            connections.erase(it);
            break;
        }
        if (op == Op::lookup)
            return bad_connection;
        if (connections.size() >= 16)
            return too_many_connections;
        const auto id = next_connection++;
        const auto shared = std::find_if(connections.begin(), connections.end(), [&](const auto &item) {
            return item.second.peer == name && item.second.status == 2;
        });
        Connection next{a, std::move(name), {}, {}};
        if (shared != connections.end()) {
            next.address = shared->second.address;
            next.status = 2;
            next.latency = shared->second.latency;
            next.probing = true;
        }
        auto inserted = connections.emplace(id, std::move(next)).first;
        if (inserted->second.status == 2) {
            event(id, inserted->second, 1);
            event(id, inserted->second, 10);
            event(id, inserted->second, 12);
        }
        vm_write32(out, id);
        return 0;
    }
    auto found = connections.find(b);
    if (found == connections.end() || found->second.context != a)
        return bad_connection;
    auto &connection = found->second;
    if (op == Op::deactivate) {
        const auto peer = connection.peer;
        connections.erase(found);
        if (udp && std::none_of(connections.begin(), connections.end(),
                                [&](const auto &item) { return item.second.peer == peer; })) {
            udp->deactivate(peer);
            relay_suspend_peer(peer);
        }
        return 0;
    }
    if (op == Op::status) {
        if (!guest_range(out, 4) || (c.gpr[6] && !guest_range(c.gpr[6], 4)) ||
            (c.gpr[7] && !guest_range(c.gpr[7], 2)))
            return invalid_argument;
        vm_write32(out, connection.status);
        uint32_t ip = 0;
        for (const auto byte : connection.address.ip)
            ip = ip << 8 | byte;
        if (c.gpr[6])
            vm_write32(c.gpr[6], ip);
        if (c.gpr[7])
            vm_write16(c.gpr[7], connection.address.port);
        return 0;
    }
    const auto destination = c.gpr[6];
    if (op == Op::info) {
        const uint32_t size = out == 3 ? 36 : out == 4 || out == 5 ? 8 : 4;
        if (!guest_range(destination, size))
            return invalid_argument;
        if (connection.status != 2)
            return bad_connection;
        if (out == 1) {
            vm_write32(destination, connection.latency);
            return 0;
        }
        if (out == 2) {
            vm_write32(destination, nominal_bandwidth_bps);
            return 0;
        }
        if (out == 3) {
            for (unsigned i = 0; i < 36; ++i)
                vm_write8(destination + i, i < connection.peer.size() ? connection.peer[i] : 0);
            return 0;
        }
        if (out == 4 || out == 5) {
            const auto address =
                out == 4 ? connection.address
                         : (relay_enabled() ? relay_local_address().value_or(udp->mapped()) : udp->mapped());
            uint32_t ip = 0;
            for (const auto byte : address.ip)
                ip = ip << 8 | byte;
            vm_write32(destination, ip);
            vm_write16(destination + 4, address.port);
            vm_write16(destination + 6, 0);
            return 0;
        }
        return invalid_argument;
    }
    return invalid_argument;
}
template <Op op> void handler(ppu_context *c) {
    std::lock_guard guard(lock);
    const auto ctx = c->gpr[3], argument = c->gpr[4], code = c->gpr[5], caller = c->lr;
    c->gpr[3] = execute(op, *c);
    const char *trace = std::getenv("TB_OFFLINE_TRACE");
    if (trace && trace[0] == '1')
        fprintf(
            stderr,
            "[rpcn-signaling-call] op=%u context=%llu argument=0x%llx code=0x%llx result=0x%08x lr=0x%08x\n",
            static_cast<unsigned>(op), static_cast<unsigned long long>(ctx),
            static_cast<unsigned long long>(argument), static_cast<unsigned long long>(code),
            static_cast<uint32_t>(c->gpr[3]), static_cast<uint32_t>(caller));
}
} // namespace
void reset_signaling() {
    std::lock_guard guard(lock);
    contexts.clear();
    connections.clear();
    callbacks.clear();
    udp.reset();
    peer_queue_clear();
}
void pump_signaling() {
    using namespace std::chrono_literals;
    std::lock_guard guard(lock);
    if (!udp) {
        std::erase_if(callbacks, [](const auto &item) {
            return !contexts.contains(item.context) ||
                   !cellSysutilQueueGuestCallbackArgs(item.opd, item.args.data());
        });
        return;
    }
    for (const auto &peer : relay_take_departed()) {
        udp->deactivate(peer);
        for (auto &[id, connection] : connections)
            if (connection.peer == peer && connection.status) {
                connection.status = 0;
                event(id, connection, 0, unreachable);
            }
    }
    for (const auto &packet : relay_take_controls())
        udp->filter(packet.payload.data(), packet.payload.size(), packet.source);
    if (status().state != State::online) {
        for (auto &[id, connection] : connections)
            if (connection.status) {
                connection.status = 0;
                event(id, connection, 0, unreachable);
            }
        udp.reset();
    } else {
        const auto notifications = udp->pump();
        const auto now = std::chrono::steady_clock::now();
        for (auto &[id, connection] : connections) {
            if (connection.status == 1 && now - connection.begin > 8s) {
                connection.status = 0;
                connection.endpoint = {};
                udp->deactivate(connection.peer);
                event(id, connection, 0, unreachable);
                continue;
            }
            if (connection.status == 1 && !connection.endpoint.valid() &&
                !(relay_enabled() ? connection.direct_address.port : connection.address.port) &&
                !relay_forced() && udp->mapped().port && now >= connection.retry) {
                Bytes request(connection.peer.begin(), connection.peer.end());
                request.push_back(0);
                connection.endpoint = submit(Request::signaling_info, std::move(request));
                connection.retry = now + 250ms;
            }
            if (connection.status && relay_enabled()) {
                relay_begin_peer(connection.peer);
                if (auto address = relay_peer_address(connection.peer)) {
                    if (auto established = udp->activate(connection.peer, *address))
                        relay_candidate(connection.peer, *address, true, *established);
                    connection.probing = true;
                }
                if (connection.direct_address.port) {
                    if (auto established = udp->activate(connection.peer, connection.direct_address))
                        relay_candidate(connection.peer, connection.direct_address, true, *established);
                }
            }
            const bool was_probing = connection.probing;
            if (connection.endpoint.valid() &&
                connection.endpoint.wait_for(0ms) == std::future_status::ready) {
                try {
                    const auto direct = signaling_address(connection.endpoint.get());
                    connection.direct_address = direct;
                    if (!relay_enabled())
                        connection.address = direct;
                    const auto established = udp->activate(connection.peer, direct);
                    if (relay_enabled() && established)
                        relay_candidate(connection.peer, direct, true, *established);
                    connection.probing = true;
                    if (established && !relay_enabled()) {
                        connection.status = 2;
                        connection.latency = *established;
                        event(id, connection, 1);
                        event(id, connection, 10);
                        event(id, connection, 12);
                    }
                } catch (const std::exception &error) {
                    fprintf(stderr, "[rpcn-signaling] peer=%s %s\n", connection.peer.c_str(), error.what());
                    // The other client may still be registering its UDP endpoint.
                    // Retry inside the activation deadline before reporting failure.
                    connection.retry = now + 250ms;
                }
            }
            for (const auto &notification : notifications)
                if (was_probing && connection.peer == notification.npid) {
                    if (relay_enabled()) {
                        relay_candidate(connection.peer, notification.address, notification.active,
                                        notification.latency_us);
                        continue;
                    }
                    if ((!connection.status && !notification.active) ||
                        (connection.status == 2 && notification.active))
                        continue;
                    connection.status = notification.active ? 2 : 0;
                    connection.latency = notification.latency_us;
                    event(id, connection, notification.active ? 1 : 0, notification.active ? 0 : unreachable);
                    if (notification.active) {
                        event(id, connection, 10);
                        event(id, connection, 12);
                    }
                }
            if (connection.status && relay_enabled()) {
                const auto selected = relay_route_info(connection.peer);
                if (selected.route && selected.logical.port) {
                    connection.address = selected.logical;
                    connection.latency = selected.latency;
                    connection.recovery = {};
                    if (connection.status != 2) {
                        connection.status = 2;
                        event(id, connection, 1);
                        event(id, connection, 10);
                        event(id, connection, 12);
                    }
                } else if (connection.status == 2) {
                    if (connection.recovery == std::chrono::steady_clock::time_point{})
                        connection.recovery = now;
                    if (now - connection.recovery > 5s) {
                        connection.status = 0;
                        udp->deactivate(connection.peer);
                        event(id, connection, 0, unreachable);
                    }
                }
            }
        }
    }
    std::erase_if(callbacks, [](const auto &item) {
        return !contexts.contains(item.context) ||
               !cellSysutilQueueGuestCallbackArgs(item.opd, item.args.data());
    });
}
void register_signaling() {
    relay_set_direct_sender(
        [](const void *data, uint32_t size, PeerAddress target, uint64_t revision) -> int32_t {
            if (size > 65507 || !target.port)
                return NP_PEER_TOO_LARGE;
            std::lock_guard guard(lock);
            return relay_direct_current(target, revision) && udp && udp->send_datagram(data, size, target)
                       ? static_cast<int32_t>(size)
                       : NP_PEER_UNREACHABLE;
        });
    static const np_peer_transport transport{
        NP_PEER_TRANSPORT_ABI,
        []() -> int64_t {
            std::lock_guard guard(lock);
            return udp ? udp->take_socket() : -1;
        },
        [](const void *packet, uint32_t size, const uint8_t ip[4], uint16_t port) -> int {
            std::lock_guard guard(lock);
            PeerAddress source;
            std::copy_n(ip, 4, source.ip.begin());
            source.port = port;
            return udp && udp->filter(packet, size, source);
        },
        [] {
            std::lock_guard guard(lock);
            if (udp)
                udp->socket_closed();
            relay_reset();
            peer_queue_clear();
            for (auto &[id, connection] : connections) {
                connection.endpoint = {};
                if (connection.status) {
                    connection.status = 0;
                    event(id, connection, 0);
                }
            }
        },
        [](const void *data, uint32_t len, const uint8_t ip[4], uint16_t port) -> int32_t {
            PeerAddress destination;
            std::copy_n(ip, 4, destination.ip.begin());
            destination.port = port;
            return relay_send(data, len, destination);
        },
        [](const uint8_t ip[4], uint16_t) -> int { return ip[0] == 198 && (ip[1] == 18 || ip[1] == 19); },
        [](void *data, uint32_t len, int peek, uint8_t ip[4], uint16_t *port, const uint8_t *connected,
           uint16_t connected_port) -> int32_t {
            PeerAddress source;
            std::optional<PeerAddress> filter;
            if (connected) {
                PeerAddress peer;
                std::copy_n(connected, 4, peer.ip.begin());
                peer.port = connected_port;
                filter = peer;
            }
            auto result = peer_queue_receive(data, len, peek != 0, source, filter);
            if (result >= 0) {
                std::copy(source.ip.begin(), source.ip.end(), ip);
                *port = source.port;
            }
            return result;
        },
        [](const void *data, uint32_t len, const uint8_t ip[4], uint16_t port) {
            PeerAddress source;
            std::copy_n(ip, 4, source.ip.begin());
            source.port = port;
            if (relay_enabled())
                relay_ingest(source, {static_cast<const unsigned char *>(data), len});
            else
                peer_queue_push(source, {static_cast<const unsigned char *>(data), len});
        },
        []() -> int64_t { return peer_queue_wake_socket(); }};
    np_set_peer_transport(&transport);
    struct Binding {
        const char *name;
        tank_battles_override_fn handler;
    };
    static constexpr Binding bindings[] = {
        {"sceNpSignalingCreateCtx", handler<Op::create>},
        {"sceNpSignalingDestroyCtx", handler<Op::destroy>},
        {"sceNpSignalingAddExtendedHandler", handler<Op::extended>},
        {"sceNpSignalingActivateConnection", handler<Op::activate>},
        {"sceNpSignalingDeactivateConnection", handler<Op::deactivate>},
        {"sceNpSignalingGetConnectionStatus", handler<Op::status>},
        {"sceNpSignalingGetConnectionInfo", handler<Op::info>},
        {"sceNpSignalingGetConnectionFromNpId", handler<Op::lookup>},
    };
    for (const auto &binding : bindings)
        tank_battles_register_override(ps3_compute_nid(binding.name), binding.handler);
}
} // namespace tb::rpcn
