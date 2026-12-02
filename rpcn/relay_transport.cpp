#include "relay_transport.h"
#include "relay_metrics.h"
#include "client.h"
#include "external/ps3recomp/libs/network/np_peer_transport.h"
#include "peer_queue.h"
#include "relay_routes.h"
#include "worker.h"
#include <curl/curl.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <openssl/rand.h>
#include <thread>
namespace tb::rpcn::relay {
namespace {
using Clock = std::chrono::steady_clock;
#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket invalid = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket invalid = -1;
void close_socket(Socket s) { close(s); }
#endif
} // namespace
struct UdpBinding::Impl {
    Allocation allocation;
    Socket socket = invalid;
    bool bound = false, winsock = false;
    uint64_t sequence = 0;
    ReplayWindow window;
    Clock::time_point next{}, heard = Clock::now(), resolve_deadline = Clock::now() + std::chrono::seconds(5);
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> resolver{nullptr, curl_easy_cleanup};
    std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> resolver_multi{nullptr, curl_multi_cleanup};
    bool resolved = false;
    static curl_socket_t resolve_socket(void *context, curlsocktype purpose, struct curl_sockaddr *address) {
        auto &self = *static_cast<Impl *>(context);
        if (self.resolved || purpose != CURLSOCKTYPE_IPCXN || address->family != AF_INET)
            return CURL_SOCKET_BAD;
        Socket fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd == invalid)
            return CURL_SOCKET_BAD;
#ifdef _WIN32
        u_long mode = 1;
        if (ioctlsocket(fd, FIONBIO, &mode)) {
            close_socket(fd);
            return CURL_SOCKET_BAD;
        }
#else
        if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
            close_socket(fd);
            return CURL_SOCKET_BAD;
        }
#endif
        if (::connect(fd, &address->addr, address->addrlen)) {
            close_socket(fd);
            return CURL_SOCKET_BAD;
        }
        self.socket = fd;
        self.resolved = true;
        // curl resolves the advertised hostname asynchronously; no TCP connection is opened.
        return CURL_SOCKET_BAD;
    }
    void resolve() {
        if (resolved)
            return;
        if (Clock::now() >= resolve_deadline)
            throw std::runtime_error("Relay UDP DNS deadline");
        int running = 0;
        if (curl_multi_perform(resolver_multi.get(), &running) != CURLM_OK)
            throw std::runtime_error("Relay UDP DNS failed");
        if (!resolved && !running)
            throw std::runtime_error("Cannot resolve advertised UDP relay");
    }
    explicit Impl(Allocation a) : allocation(std::move(a)) {}
    ~Impl() {
        if (resolver_multi && resolver)
            curl_multi_remove_handle(resolver_multi.get(), resolver.get());
        if (socket != invalid)
            close_socket(socket);
#ifdef _WIN32
        if (winsock)
            WSACleanup();
#endif
    }
    bool send(unsigned char kind, Member member, std::span<const unsigned char> payload,
              uint64_t route_generation = 1) {
        if (sequence == std::numeric_limits<uint64_t>::max())
            return false;
        auto bytes = seal(allocation, true,
                          {kind, sequence++, member, {payload.begin(), payload.end()}, route_generation});
        return ::send(socket, reinterpret_cast<const char *>(bytes.data()), bytes.size(), 0) ==
               static_cast<int>(bytes.size());
    }
};
UdpBinding::UdpBinding(Allocation a) : impl_(std::make_unique<Impl>(std::move(a))) {
#ifdef _WIN32
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data))
        throw std::runtime_error("Relay Winsock startup failed");
    impl_->winsock = true;
#endif
    const auto &e = impl_->allocation.endpoints;
    if (!(e.flags & 1))
        throw std::runtime_error("Server has no UDP relay");
    auto &i = *impl_;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        throw std::runtime_error("Cannot initialize relay resolver");
    if (!(curl_version_info(CURLVERSION_NOW)->features & CURL_VERSION_ASYNCHDNS))
        throw std::runtime_error("Relay requires asynchronous DNS support");
    i.resolver.reset(curl_easy_init());
    i.resolver_multi.reset(curl_multi_init());
    if (!i.resolver || !i.resolver_multi)
        throw std::runtime_error("Cannot allocate relay resolver");
    const auto url = "https://" + e.udp_host + ":" + std::to_string(e.udp_port) + "/";
    auto okay = [](CURLcode result) {
        if (result != CURLE_OK)
            throw std::runtime_error("Cannot configure relay resolver");
    };
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_URL, url.c_str()));
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_PROXY, ""));
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_CONNECT_ONLY, 1L));
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_NOSIGNAL, 1L));
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4));
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_OPENSOCKETFUNCTION, Impl::resolve_socket));
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_OPENSOCKETDATA, &i));
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_CONNECTTIMEOUT_MS, 5000L));
    okay(curl_easy_setopt(i.resolver.get(), CURLOPT_TIMEOUT_MS, 5000L));
    if (curl_multi_add_handle(i.resolver_multi.get(), i.resolver.get()) != CURLM_OK)
        throw std::runtime_error("Cannot start relay DNS");
}
UdpBinding::~UdpBinding() = default;
bool UdpBinding::ready() const {
    return impl_->bound && Clock::now() - impl_->heard < std::chrono::seconds(15);
}
int64_t UdpBinding::wait_socket() const {
    return impl_->resolved && impl_->socket != invalid ? static_cast<int64_t>(impl_->socket) : -1;
}
bool UdpBinding::send(Member to, std::span<const unsigned char> data, uint64_t route_generation) {
    return ready() && data.size() <= 1118 && impl_->send(3, to, data, route_generation);
}
std::vector<Datagram> UdpBinding::pump() {
    std::vector<Datagram> result;
    auto &i = *impl_;
    i.resolve();
    if (!i.resolved)
        return result;
    auto now = Clock::now();
    if (i.bound && now - i.heard > std::chrono::seconds(15)) {
        i.bound = false;
        i.next = now;
    }
    if (now >= i.next) {
        if (i.bound)
            i.send(4, {}, {});
        else {
            std::array<unsigned char, 16> nonce{};
            if (RAND_bytes(nonce.data(), nonce.size()) != 1)
                throw std::runtime_error("Relay random generator failed");
            i.send(1, {}, nonce);
        }
        i.next = now + (i.bound ? std::chrono::seconds(5) : std::chrono::seconds(1));
    }
    for (unsigned count = 0; count < 64; ++count) {
        std::array<unsigned char, 1201> b{};
        const auto n = ::recv(i.socket, reinterpret_cast<char *>(b.data()), b.size(), 0);
        if (n < 0)
            break;
        if (n > 1200)
            continue;
        try {
            auto frame = open(i.allocation, false, std::span(b.data(), static_cast<size_t>(n)));
            if (!i.window.accept(frame.seq))
                continue;
            if (frame.kind == 6 && frame.member == Member{} && frame.payload.size() == 16)
                i.send(7, {}, frame.payload);
            else if (frame.kind == 2 && frame.member == Member{} && frame.payload.size() == 16) {
                i.bound = true;
                i.heard = now;
            } else if (frame.kind == 5)
                i.heard = now;
            else if (frame.kind == 3 && i.bound) {
                i.heard = now;
                result.push_back(
                    {frame.member, std::move(frame.payload), Clock::now(), frame.route_generation});
            }
        } catch (const std::exception &) {
        }
    }
    return result;
}
} // namespace tb::rpcn::relay
namespace tb::rpcn {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
struct Intent {
    std::vector<unsigned char> title;
    uint64_t room = 0, revision = 0;
};
std::atomic<RelayDirectSender> direct_sender{nullptr};
struct PairSelection {
    relay::Member member{};
    PeerAddress physical{}, logical{};
    bool direct_ready = false, relay_ready = false, prefer_relay = false, started = false, timed_out = false,
         ever_committed = false;
    uint32_t direct_latency = 0, relay_latency = 0;
    uint64_t generation = 1, direct_sent = 0, direct_received = 0;
    unsigned selected = 0, proposed = 0;
    Clock::time_point begin = Clock::now(), retry{};
    std::future<Reply> pending;
};
#ifdef _WIN32
using relay_socket = SOCKET;
constexpr relay_socket relay_invalid_socket = INVALID_SOCKET;
#else
using relay_socket = int;
constexpr relay_socket relay_invalid_socket = -1;
#endif

// Wakes the relay worker from another thread: a loopback UDP socket connected
// to itself, so one portable handle is both the signal and the waitable.
struct WakeSocket {
    relay_socket fd = relay_invalid_socket;
    WakeSocket() {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof address;
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd == relay_invalid_socket || ::bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0 ||
            ::getsockname(fd, reinterpret_cast<sockaddr *>(&address), &length) != 0 ||
            ::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0) {
            close();
            return;
        }
#ifdef _WIN32
        u_long mode = 1;
        ioctlsocket(fd, FIONBIO, &mode);
#else
        fcntl(fd, F_SETFL, O_NONBLOCK);
#endif
    }
    ~WakeSocket() { close(); }
    void close() {
        if (fd != relay_invalid_socket) {
#ifdef _WIN32
            closesocket(fd);
#else
            ::close(fd);
#endif
            fd = relay_invalid_socket;
        }
    }
    void notify() const {
        if (fd != relay_invalid_socket) {
            const char byte = 1;
            (void)::send(fd, &byte, 1, 0);   // A full buffer already means "awake".
        }
    }
    void drain() const {
        char bytes[64];
        if (fd != relay_invalid_socket)
            while (::recv(fd, bytes, sizeof bytes, 0) > 0) {
            }
    }
};

// Developer comparisons only: TB_RELAY_WORKER=poll restores the earlier fixed
// 10 ms polling loop. TB_RELAY_WORKER_CONTROL names a file whose content "poll"
// selects it during a running session, so both schedules can be measured in one
// match. Called only from the worker thread.
bool relay_worker_polls() {
    static const bool polls = [] {
        const char *mode = std::getenv("TB_RELAY_WORKER");
        return mode && std::string_view(mode) == "poll";
    }();
    static const char *control = std::getenv("TB_RELAY_WORKER_CONTROL");
    if (polls || !control || !*control)
        return polls;
    static bool selected = false;
    static auto checked = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - checked >= std::chrono::milliseconds(250)) {
        checked = now;
        char text[8]{};
        if (FILE *file = std::fopen(control, "rb")) {
            const auto count = std::fread(text, 1, sizeof text - 1, file);
            std::fclose(file);
            const bool next = count >= 4 && std::string_view(text, 4) == "poll";
            if (next != selected)
                std::fprintf(stderr, "[rpcn-relay] worker schedule: %s\n", next ? "10 ms polling" : "event-driven");
            selected = next;
        }
    }
    return selected;
}

// Blocks until a datagram can be read, the worker is woken, or `limit` passes.
void wait_for_work(const WakeSocket &wake, int64_t transport, std::chrono::milliseconds limit) {
    if (relay_worker_polls() || wake.fd == relay_invalid_socket) {
        std::this_thread::sleep_for(limit);
        return;
    }
#ifdef _WIN32
    WSAPOLLFD fds[2]{};
    fds[0].fd = wake.fd;
    fds[0].events = POLLRDNORM;
    ULONG count = 1;
    if (transport >= 0) {
        fds[1].fd = static_cast<SOCKET>(transport);
        fds[1].events = POLLRDNORM;
        count = 2;
    }
    (void)WSAPoll(fds, count, static_cast<INT>(limit.count()));
#else
    pollfd fds[2]{};
    fds[0].fd = wake.fd;
    fds[0].events = POLLIN;
    nfds_t count = 1;
    if (transport >= 0) {
        fds[1].fd = static_cast<int>(transport);
        fds[1].events = POLLIN;
        count = 2;
    }
    (void)::poll(fds, count, static_cast<int>(limit.count()));
#endif
    wake.drain();
}

struct Runtime {
    std::mutex mutex;
    WakeSocket wake;
    Intent intent;
    std::optional<std::pair<relay::Id, relay::Id>> identity;
    std::optional<PeerAddress> local;
    std::deque<RelayControl> controls;
    std::deque<std::string> departed;
    uint64_t sent_bytes = 0, received_bytes = 0;
    uint32_t maximum_payload = 0;
    uint64_t oversized = 0;
    relay::Routes routes;
    std::map<std::string, PairSelection> pairs;
    std::vector<relay::Ready> early_ready;
    bool bound = false;
    uint32_t maximum_send = 1118;
    std::deque<relay::Datagram> outgoing;
    std::deque<relay::Id> revoked;
    Worker worker;
    void install_ready(const relay::Ready &ready) {
        if (identity && identity->first == ready.allocation && identity->second == ready.epoch) {
            if (auto address = routes.install(ready.npid, ready.peer)) {
                auto &p = pairs[ready.npid];
                p.member = ready.peer;
                p.logical = *address;
            }
        }
    }
    Runtime() {
        worker.start([this](WorkerStopToken stop) { run(stop); });
    }
    ~Runtime() {
        worker.request_stop();
        wake.notify();
        if (worker.joinable())
            worker.join();
    }
    void run(WorkerStopToken stop) {
        Intent active;
        std::optional<relay::Allocation> allocation;
        std::unique_ptr<relay::UdpBinding> udp;
        std::unique_ptr<relay::WssBinding> wss;
        unsigned wss_retries = 0;
        bool reconnect_wss = false, relay_unavailable = false;
        std::future<Reply> pending;
        bool refreshing = false;
        Clock::time_point refresh{}, expiry{}, report{}, setup_started{};
        bool binding_reported = false;
        uint64_t session = 0;
        while (!stop.stop_requested()) {
            bool handed_off = false;   // Datagrams queued in a binding that flushes in pump().
            Intent next;
            std::deque<relay::Id> removed;
            {
                std::lock_guard guard(mutex);
                next = intent;
                removed.swap(revoked);
            }
            if (allocation && std::find(removed.begin(), removed.end(), allocation->id) != removed.end()) {
                allocation.reset();
                udp.reset();
                wss.reset();
                pending = {};
                std::lock_guard guard(mutex);
                this->identity.reset();
                local.reset();
                bound = false;
                routes.clear();
                pairs.clear();
                early_ready.clear();
                controls.clear();
                outgoing.clear();
                peer_queue_clear();
            }
            auto identity = status();
            if (next.revision != active.revision || relationships().generation != session ||
                identity.state != State::online) {
                if (allocation)
                    submit(Request::relay_release, relay::allocation_identity(*allocation));
                {
                    std::lock_guard guard(mutex);
                    this->identity.reset();
                    local.reset();
                    controls.clear();
                    routes.clear();
                    pairs.clear();
                    early_ready.clear();
                }
                active = std::move(next);
                session = relationships().generation;
                allocation.reset();
                udp.reset();
                wss.reset();
                pending = {};
                refreshing = false;
                binding_reported = false;
                wss_retries = 0;
                reconnect_wss = false;
                relay_unavailable = false;
                if (active.room && active.title.size() == 12 && identity.relay_capabilities) {
                    setup_started = Clock::now();
                    auto bytes = active.title;
                    for (unsigned i = 0; i < 8; ++i)
                        bytes.push_back(active.room >> (8 * i));
                    pending = submit(Request::relay_allocate, std::move(bytes));
                }
            }
            try {
                if (pending.valid() && pending.wait_for(0ms) == std::future_status::ready) {
                    auto reply = pending.get();
                    if (!refreshing) {
                        allocation = relay::allocation(reply.body);
                        {
                            std::lock_guard guard(mutex);
                            this->identity = std::pair(allocation->id, allocation->epoch);
                            auto member = allocation->member;
                            for (const auto &ready : early_ready)
                                install_ready(ready);
                            early_ready.clear();
                            local = PeerAddress{{198, 18, static_cast<unsigned char>(member.id >> 8),
                                                 static_cast<unsigned char>(member.id)},
                                                3658};
                        }
                        const char *mode = std::getenv("TB_RPCN_RELAY");
                        if ((!mode || std::string_view(mode) != "wss") && (allocation->endpoints.flags & 1)) {
                            try {
                                udp = std::make_unique<relay::UdpBinding>(*allocation);
                            } catch (const std::exception &error) {
                                if (!(allocation->endpoints.flags & 2) ||
                                    (mode && std::string_view(mode) == "udp"))
                                    throw;
                                std::fprintf(stderr, "[rpcn-relay] UDP unavailable: %s\n", error.what());
                            }
                        }
                        expiry = Clock::now() + std::chrono::seconds(allocation->lifetime);
                        refresh = Clock::now() + std::chrono::seconds(allocation->lifetime / 2);
                        std::fprintf(stderr, "[rpcn-relay] allocated room=%llu\n",
                                     static_cast<unsigned long long>(active.room));
                    } else {
                        if (reply.body.size() < 7 || reply.body[0])
                            throw std::runtime_error("Relay allocation refresh failed");
                        const auto &body = reply.body;
                        uint32_t life = 0;
                        for (unsigned i = 0; i < 4; ++i)
                            life |= uint32_t(body[1 + i]) << (8 * i);
                        const auto size = unsigned(body[5]) | unsigned(body[6]) << 8;
                        if (life < 10 || life > 3600 || size > 512 || body.size() != 7 + size)
                            throw std::runtime_error("Invalid relay refresh reply");
                        allocation->ticket.assign(body.begin() + 7, body.end());
                        expiry = Clock::now() + std::chrono::seconds(life);
                        refresh = Clock::now() + std::chrono::seconds(life / 2);
                        refreshing = false;
                        if (reconnect_wss) {
                            wss = std::make_unique<relay::WssBinding>(*allocation, server_ca());
                            reconnect_wss = false;
                        }
                    }
                }
                if (allocation) {
                    std::lock_guard guard(mutex);
                    const char *mode = std::getenv("TB_RPCN_RELAY");
                    for (auto &[name, pair] : pairs) {
                        if (!pair.member.id || pair.selected || !pair.started || pair.timed_out)
                            continue;
                        if (Clock::now() - pair.begin >= 8s) {
                            pair.timed_out = true;
                            pair.pending = {};
                            routes.erase(name);
                            std::fprintf(stderr,
                                         "[rpcn-relay] peer=%s route setup deadline (direct=%d relay=%d)\n",
                                         name.c_str(), pair.direct_ready, pair.relay_ready);
                            continue;
                        }
                        if (pair.pending.valid() && pair.pending.wait_for(0ms) == std::future_status::ready) {
                            auto reply = pair.pending.get();
                            if (reply.body.empty())
                                pair.retry = Clock::now() + 250ms;
                        }
                        const bool forced =
                            mode && (std::string_view(mode) == "udp" || std::string_view(mode) == "wss");
                        unsigned wanted = 0;
                        if (!forced && !pair.prefer_relay && pair.direct_ready)
                            wanted = 1;
                        else if (pair.relay_ready &&
                                 (forced || pair.prefer_relay || Clock::now() - pair.begin >= 1500ms))
                            wanted = 2;
                        if (wanted && !pair.pending.valid() && Clock::now() >= pair.retry) {
                            auto bytes = relay::allocation_identity(*allocation);
                            bytes.push_back(pair.member.id);
                            bytes.push_back(pair.member.id >> 8);
                            for (unsigned i = 0; i < 8; ++i)
                                bytes.push_back(pair.member.generation >> (8 * i));
                            for (unsigned i = 0; i < 8; ++i)
                                bytes.push_back(pair.generation >> (8 * i));
                            bytes.push_back(wanted);
                            pair.pending = submit(Request::relay_route, std::move(bytes));
                            pair.proposed = wanted;
                            pair.retry = Clock::now() + 250ms;
                        }
                    }
                }
                if (allocation) {
                    bool failed = false;
                    {
                        std::lock_guard guard(mutex);
                        failed = !pairs.empty() &&
                                 std::all_of(pairs.begin(), pairs.end(),
                                             [](const auto &item) { return item.second.timed_out; });
                    }
                    if (failed)
                        throw std::runtime_error("Relay peer setup failed: no agreed reachable route");
                }
                if (allocation && Clock::now() >= expiry)
                    throw std::runtime_error("Relay allocation expired");
                if (allocation && !pending.valid() && Clock::now() >= refresh) {
                    pending = submit(Request::relay_refresh, relay::allocation_identity(*allocation));
                    refreshing = true;
                    refresh = Clock::now() + 5s;
                }
                if (allocation && !wss && !reconnect_wss && !relay_unavailable &&
                    (allocation->endpoints.flags & 2)) {
                    const char *mode = std::getenv("TB_RPCN_RELAY");
                    const bool force_wss = mode && std::string_view(mode) == "wss";
                    const bool force_udp = mode && std::string_view(mode) == "udp";
                    if (force_wss ||
                        (!force_udp && (!udp || !udp->ready()) && Clock::now() - setup_started >= 1s)) {
                        udp.reset();
                        wss = std::make_unique<relay::WssBinding>(*allocation, server_ca());
                        binding_reported = false;
                    }
                }
                if (udp || wss) {
                    std::vector<relay::Datagram> received;
                    if (wss) {
                        try {
                            received = wss->pump();
                        } catch (const std::exception &error) {
                            std::fprintf(stderr, "[rpcn-relay] %s\n", error.what());
                            wss.reset();
                            if (++wss_retries > 2) {
                                relay_unavailable = true;
                                std::lock_guard guard(mutex);
                                bound = false;
                                outgoing.clear();
                                continue;
                            }
                            reconnect_wss = true;
                            if (!pending.valid()) {
                                pending =
                                    submit(Request::relay_refresh, relay::allocation_identity(*allocation));
                                refreshing = true;
                            }
                            {
                                std::lock_guard guard(mutex);
                                bound = false;
                                outgoing.clear();
                            }
                            std::this_thread::sleep_for(10ms);
                            continue;
                        }
                    } else {
                        try {
                            received = udp->pump();
                        } catch (const std::exception &error) {
                            const char *mode = std::getenv("TB_RPCN_RELAY");
                            if (!(allocation->endpoints.flags & 2)) {
                                udp.reset();
                                relay_unavailable = true;
                            } else if (mode && std::string_view(mode) == "udp")
                                throw;
                            std::fprintf(stderr, "[rpcn-relay] UDP failed, preparing WSS: %s\n",
                                         error.what());
                            udp.reset();
                            if (!relay_unavailable) {
                                wss = std::make_unique<relay::WssBinding>(*allocation, server_ca());
                                received = wss->pump();
                            }
                        }
                    }
                    const bool transport_ready = wss ? wss->ready() : (udp && udp->ready());
                    if (transport_ready && !binding_reported) {
                        binding_reported = true;
                        std::fprintf(
                            stderr,
                            "[rpcn-relay] %s binding ready setup_ms=%lld (peer handshake still required)\n",
                            wss ? "WSS" : "UDP",
                            static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                       Clock::now() - setup_started)
                                                       .count()));
                    }
                    std::deque<relay::Datagram> sends;
                    {
                        std::lock_guard guard(mutex);
                        bound = intent.revision == active.revision && transport_ready;
                        maximum_send = wss ? 65507 : 1118;
                        if (intent.revision == active.revision)
                            sends.swap(outgoing);
                        else
                            outgoing.clear();
                    }
                    handed_off = !sends.empty();
                    for (auto &datagram : sends) {
                        if(relay_metrics_enabled())relay_metric(0,std::chrono::duration<double,std::micro>(Clock::now()-datagram.created).count(),sends.size());
                        if (Clock::now() - datagram.created >= 1s)
                            continue;
                        bool allowed = datagram.route_generation == 0, retain = false, known = false;
                        {
                            std::lock_guard guard(mutex);
                            if (intent.revision != active.revision)
                                continue;
                            for (const auto &[name, p] : pairs)
                                if (p.member == datagram.sender) {
                                    known = true;
                                    if (datagram.route_generation != 0)
                                        allowed =
                                            p.selected == 2 && p.generation == datagram.route_generation;
                                    retain = p.ever_committed && !p.timed_out &&
                                             p.generation == datagram.route_generation;
                                }
                        }
                        if (!known && datagram.route_generation == 1)
                            allowed = true;
                        if (transport_ready && allowed &&
                            (wss ? wss->send(datagram.sender, datagram.payload, datagram.route_generation)
                                 : udp->send(datagram.sender, datagram.payload, datagram.route_generation)))
                            {relay_packet_trace(1,datagram.payload.data(),datagram.payload.size());sent_bytes += datagram.payload.size();}
                        else if (retain) {
                            std::lock_guard guard(mutex);
                            if (intent.revision == active.revision &&
                                outgoing.size() < (maximum_send > 1118 ? 16 : 256))
                                outgoing.push_back(std::move(datagram));
                        }
                    }
                    auto queue_generation = peer_queue_generation();
                    for (const auto &datagram : received) {
                        std::optional<PeerAddress> source;
                        {
                            std::lock_guard guard(mutex);
                            if (intent.revision == active.revision) {
                                source = routes.address(datagram.sender);
                                const bool control = datagram.payload.size() == 45 &&
                                                     !std::memcmp(datagram.payload.data(), "TBP1", 4);
                                if (control && datagram.route_generation != 0)
                                    source.reset();
                                for (const auto &[name, p] : pairs)
                                    if (p.member == datagram.sender && !control &&
                                        (p.selected != 2 || p.generation != datagram.route_generation))
                                        source.reset();
                            }
                        }
                        if (source) {
                            received_bytes += datagram.payload.size();
                            if (datagram.payload.size() == 45 &&
                                !std::memcmp(datagram.payload.data(), "TBP1", 4)) {
                                std::lock_guard guard(mutex);
                                if (controls.size() < 64)
                                    controls.push_back({*source, datagram.payload});
                            } else
                                peer_queue_push(*source, datagram.payload, queue_generation);
                        }
                    }
                } else {
                    std::lock_guard guard(mutex);
                    bound = false;
                    outgoing.clear();
                }
            } catch (const std::exception &error) {
                std::fprintf(stderr, "[rpcn-relay] %s\n", error.what());
                if (allocation)
                    submit(Request::relay_release, relay::allocation_identity(*allocation));
                allocation.reset();
                udp.reset();
                wss.reset();
                pending = {};
                std::lock_guard guard(mutex);
                this->identity.reset();
                local.reset();
                bound = false;
                routes.clear();
                pairs.clear();
                early_ready.clear();
                outgoing.clear();
                controls.clear();
                peer_queue_clear();
            }
            if (allocation && Clock::now() >= report) {
                uint32_t maximum;
                uint64_t large;
                {
                    std::lock_guard guard(mutex);
                    maximum = maximum_payload;
                    large = oversized;
                    for (const auto &[name, p] : pairs)
                        if (p.selected == 1)
                            std::fprintf(
                                stderr,
                                "[rpcn-relay] peer=%s route=direct sent_bytes=%llu received_bytes=%llu\n",
                                name.c_str(), static_cast<unsigned long long>(p.direct_sent),
                                static_cast<unsigned long long>(p.direct_received));
                }
                std::fprintf(stderr,
                             "[rpcn-relay] route=%s sent_bytes=%llu received_bytes=%llu max_guest=%u "
                             "oversized=%llu\n",
                             wss ? "relay-wss" : "relay-udp", static_cast<unsigned long long>(sent_bytes),
                             static_cast<unsigned long long>(received_bytes), maximum,
                             static_cast<unsigned long long>(large));
                report = Clock::now() + 10s;
            }
            // Event-driven: a received datagram or a game send wakes the worker at
            // once, so relaying adds no polling delay. Timers keep a 10 ms ceiling.
            bool backlog;
            {
                std::lock_guard guard(mutex);
                backlog = (!outgoing.empty() && bound) || handed_off;
            }
            wait_for_work(wake, wss ? wss->wait_socket() : udp ? udp->wait_socket() : -1,
                          backlog ? 0ms : 10ms);
        }
        if (allocation)
            submit(Request::relay_release, relay::allocation_identity(*allocation));
    }
};
Runtime &runtime() {
    (void)peer_queue_wake_socket();
    static Runtime value;
    return value;
}
} // namespace
bool relay_enabled() { return status().relay_capabilities != 0; }
void relay_set_direct_sender(RelayDirectSender sender) { direct_sender.store(sender); }
bool relay_direct_current(PeerAddress target, uint64_t revision) {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    return r.identity && r.intent.revision == revision &&
           std::any_of(r.pairs.begin(), r.pairs.end(), [&](const auto &item) {
               return item.second.selected == 1 && item.second.physical == target;
           });
}
void relay_begin_peer(const std::string &name) {
    if (!relay_enabled())
        return;
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    auto &p = r.pairs[name];
    if (!p.started) {
        p.started = true;
        p.begin = Clock::now();
    }
}
void relay_suspend_peer(const std::string &name) {
    if (!relay_enabled())
        return;
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    auto it = r.pairs.find(name);
    if (it == r.pairs.end())
        return;
    auto &p = it->second;
    p.started = false;
    p.ever_committed = false;
    p.timed_out = false;
    p.selected = 0;
    p.proposed = 0;
    p.pending = {};
    p.direct_ready = false;
    p.relay_ready = false;
    peer_queue_discard(p.logical);
    std::erase_if(r.outgoing, [&](const auto &d) { return d.sender == p.member; });
}
void relay_candidate(const std::string &name, PeerAddress address, bool active, uint32_t latency) {
    if (!relay_enabled())
        return;
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    auto &p = r.pairs[name];
    if (!p.started) {
        p.started = true;
        p.begin = Clock::now();
    }
    const bool relay = relay::Routes::synthetic(address);
    if (relay) {
        p.relay_ready = active;
        p.relay_latency = latency;
    } else {
        p.physical = address;
        p.direct_ready = active;
        p.direct_latency = latency;
    }
    if (!active && p.selected == (relay ? 2u : 1u)) {
        p.selected = 0;
        p.proposed = 0;
        p.pending = {};
        ++p.generation;
        p.prefer_relay = true;
        p.begin = Clock::now();
        std::fprintf(stderr, "[rpcn-relay] peer=%s recovering route generation=%llu\n", name.c_str(),
                     static_cast<unsigned long long>(p.generation));
    }
}
RelayRouteInfo relay_route_info(const std::string &name) {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    auto it = r.pairs.find(name);
    if (it == r.pairs.end())
        return {};
    auto &p = it->second;
    return {p.logical, static_cast<uint8_t>(p.selected),
            p.selected == 1 ? p.direct_latency : p.relay_latency};
}
void relay_route_ack(std::span<const unsigned char> b) {
    if (b.size() != 51)
        return;
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    if (!r.identity || !std::equal(b.begin(), b.begin() + 16, r.identity->first.begin()) ||
        !std::equal(b.begin() + 16, b.begin() + 32, r.identity->second.begin()))
        return;
    relay::Member member{uint16_t(b[32] | uint16_t(b[33]) << 8), 0};
    uint64_t generation = 0;
    for (unsigned i = 0; i < 8; ++i) {
        member.generation |= uint64_t(b[34 + i]) << (8 * i);
        generation |= uint64_t(b[42 + i]) << (8 * i);
    }
    const unsigned route = b[50];
    if (route > 2 || !generation)
        return;
    for (auto &[name, p] : r.pairs)
        if (p.member == member && generation >= p.generation) {
            if (!route) {
                if (generation == p.generation && p.selected)
                    continue;
                if (generation > p.generation) {
                    p.begin = Clock::now();
                    p.started = true;
                    p.timed_out = false;
                }
                peer_queue_discard(p.logical);
                std::erase_if(r.outgoing, [&](const auto &d) {
                    return d.sender == p.member && d.route_generation != generation;
                });
                p.generation = generation;
                p.prefer_relay = true;
                p.selected = 0;
                p.proposed = 0;
                p.pending = {};
                p.retry = {};
                continue;
            }
            if (generation != p.generation || route != p.proposed ||
                (route == 1 ? !p.direct_ready : !p.relay_ready))
                continue;
            p.selected = route;
            p.ever_committed = true;
            std::fprintf(stderr, "[rpcn-relay] peer=%s committed=%s generation=%llu\n", name.c_str(),
                         route == 1 ? "direct" : "relay", static_cast<unsigned long long>(generation));
        }
}
void relay_ingest(PeerAddress source, std::span<const unsigned char> payload) {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    for (auto &[name, p] : r.pairs)
        if (p.physical == source && p.member.id) {
            if (p.selected == 1 && peer_queue_push(p.logical, payload))
                p.direct_received += payload.size();
            return;
        }
    if (!r.identity)
        peer_queue_push(source, payload);
}
bool relay_forced() {
    const char *mode = std::getenv("TB_RPCN_RELAY");
    return mode && (std::string_view(mode) == "udp" || std::string_view(mode) == "wss");
}
void relay_peer_ready(std::span<const unsigned char> body) {
    auto ready = relay::peer_ready(body);
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    if (!r.identity && r.intent.room && r.early_ready.size() < 64)
        r.early_ready.push_back(ready);
    else
        r.install_ready(ready);
}
void relay_peer_gone(std::span<const unsigned char> b) {
    if (b.size() != 42)
        return;
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    if (!r.identity || !std::equal(b.begin(), b.begin() + 16, r.identity->first.begin()) ||
        !std::equal(b.begin() + 16, b.begin() + 32, r.identity->second.begin()))
        return;
    relay::Member member;
    member.id = b[32] | uint16_t(b[33]) << 8;
    for (unsigned i = 0; i < 8; ++i)
        member.generation |= uint64_t(b[34 + i]) << (8 * i);
    if (auto name = r.routes.erase_member(member)) {
        r.pairs.erase(*name);
        if (r.departed.size() < 64)
            r.departed.push_back(*name);
        r.controls.clear();
        r.outgoing.clear();
        peer_queue_clear();
    }
}
std::vector<std::string> relay_take_departed() {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    std::vector<std::string> names;
    while (!r.departed.empty()) {
        names.push_back(std::move(r.departed.front()));
        r.departed.pop_front();
    }
    return names;
}
std::optional<PeerAddress> relay_peer_address(const std::string &npid) {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    return r.routes.named(npid);
}
std::optional<PeerAddress> relay_local_address() {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    return r.local;
}
std::vector<RelayControl> relay_take_controls() {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    std::vector<RelayControl> out;
    while (!r.controls.empty()) {
        out.push_back(std::move(r.controls.front()));
        r.controls.pop_front();
    }
    return out;
}
std::optional<PeerAddress> relay_install_peer(std::string npid, relay::Member member) {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    return r.routes.install(std::move(npid), member);
}
int32_t relay_send(const void *data, uint32_t len, PeerAddress destination) {
    if (!relay::Routes::synthetic(destination))
        return NP_PEER_PASS;
    if (len > 65507 || (len && !data))
        return NP_PEER_TOO_LARGE;
    auto &r = runtime();
    std::unique_lock guard(r.mutex);
    auto member = r.routes.resolve(destination);
    if (!member)
        return NP_PEER_UNREACHABLE;
    const bool control = len == 45 && !std::memcmp(data, "TBP1", 4);
    auto pair = std::find_if(r.pairs.begin(), r.pairs.end(),
                             [&](const auto &item) { return item.second.member == *member; });
    if (!control && pair != r.pairs.end()) {
        auto &p = pair->second;
        if (p.timed_out || (!p.selected && !p.ever_committed))
            return NP_PEER_WOULD_BLOCK;
        if (p.selected == 1) {
            const auto physical = p.physical;
            const auto revision = r.intent.revision;
            const auto generation = p.generation;
            auto sender = direct_sender.load();
            guard.unlock();
            const auto result = sender ? sender(data, len, physical, revision) : NP_PEER_UNREACHABLE;
            guard.lock();
            pair = std::find_if(r.pairs.begin(), r.pairs.end(),
                                [&](const auto &item) { return item.second.member == *member; });
            if (result == static_cast<int32_t>(len)) {
                if (pair != r.pairs.end() && r.intent.revision == revision)
                    pair->second.direct_sent += len;
                return result;
            }
            if (pair == r.pairs.end() || !r.identity || r.intent.revision != revision)
                return NP_PEER_UNREACHABLE;
            auto &current = pair->second;
            if (current.selected == 1 && current.generation == generation) {
                current.selected = 0;
                current.proposed = 0;
                current.pending = {};
                current.direct_ready = false;
                current.prefer_relay = true;
                ++current.generation;
                current.begin = Clock::now();
                current.retry = {};
                std::fprintf(stderr, "[rpcn-relay] peer=%s direct send failed; recovering generation=%llu\n",
                             pair->first.c_str(), static_cast<unsigned long long>(current.generation));
            }
            // The failed datagram was not sent. Hold it for the agreed replacement route.
        }
    }
    r.maximum_payload = std::max(r.maximum_payload, len);
    if (len > r.maximum_send) {
        ++r.oversized;
        return NP_PEER_TOO_LARGE;
    }
    const bool recovering =
        !control && pair != r.pairs.end() && pair->second.ever_committed && !pair->second.timed_out;
    if ((!r.bound && !recovering) || r.outgoing.size() >= (r.maximum_send > 1118 ? 16 : 256))
        return NP_PEER_WOULD_BLOCK;
    const auto *bytes = static_cast<const unsigned char *>(data);
    relay::Bytes payload;
    if (len)
        payload.assign(bytes, bytes + len);
    const uint64_t generation = control ? 0 : pair != r.pairs.end() ? pair->second.generation : 1;
    relay_packet_trace(0,payload.data(),payload.size());
    r.outgoing.push_back({*member, std::move(payload), Clock::now(), generation});
    r.wake.notify();
    return static_cast<int32_t>(len);
}
void relay_enter_room(std::span<const unsigned char> title, uint64_t room) {
    if (!status().relay_capabilities)
        return;
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    r.routes.clear();
    r.pairs.clear();
    r.early_ready.clear();
    r.controls.clear();
    r.identity.reset();
    r.local.reset();
    r.outgoing.clear();
    r.bound = false;
    peer_queue_clear();
    r.intent = {{title.begin(), title.end()}, room, r.intent.revision + 1};
    r.wake.notify();
}
void relay_leave_room(uint64_t room) {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    if (r.intent.room == room) {
        r.routes.clear();
        r.pairs.clear();
        r.early_ready.clear();
        r.controls.clear();
        r.identity.reset();
        r.local.reset();
        r.outgoing.clear();
        r.bound = false;
        r.wake.notify();
        peer_queue_clear();
        r.intent.room = 0;
        ++r.intent.revision;
    }
}
void relay_revoked(std::span<const unsigned char> body) {
    if (body.size() != 33)
        return;
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    if (r.revoked.size() < 64) {
        relay::Id id;
        std::copy_n(body.begin(), 16, id.begin());
        r.revoked.push_back(id);
    }
}
void relay_reset() {
    auto &r = runtime();
    std::lock_guard guard(r.mutex);
    r.routes.clear();
    r.pairs.clear();
    r.early_ready.clear();
    r.controls.clear();
    r.identity.reset();
    r.local.reset();
    r.outgoing.clear();
    r.bound = false;
    peer_queue_clear();
    r.intent.room = 0;
    ++r.intent.revision;
}
} // namespace tb::rpcn
