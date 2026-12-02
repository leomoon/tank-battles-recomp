#include "relay_transport.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <curl/curl.h>
#include <deque>
#include <filesystem>
#include <stdexcept>

namespace tb::rpcn::relay {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr size_t maximum = 65543;
void require(CURLcode code) {
    if (code != CURLE_OK)
        throw std::runtime_error(std::string("Relay WSS: ") + curl_easy_strerror(code));
}
void put(Bytes &b, uint64_t value, size_t n) {
    for (size_t i = 0; i < n; ++i)
        b.push_back(value >> (8 * i));
}
uint64_t number(std::span<const unsigned char> b) {
    uint64_t v = 0;
    for (size_t i = 0; i < b.size(); ++i)
        v |= uint64_t(b[i]) << (8 * i);
    return v;
}
void member(Bytes &b, Member m) {
    put(b, m.id, 2);
    put(b, m.generation, 8);
}
Member member(std::span<const unsigned char> b) {
    return {static_cast<uint16_t>(number(b.first(2))), number(b.subspan(2, 8))};
}
} // namespace
struct WssBinding::Impl {
    Allocation allocation;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy{nullptr, curl_easy_cleanup};
    std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi{nullptr, curl_multi_cleanup};
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers{nullptr, curl_slist_free_all};
    bool connected = false, authenticated = false, subprotocol = false;
    Clock::time_point deadline = Clock::now() + 5s, last_ping = Clock::now(),
                      pong_deadline = Clock::time_point::max();
    Bytes message, control, ping;
    struct Pending {
        Bytes bytes;
        unsigned flags;
        size_t offset = 0;
        Clock::time_point created = Clock::now();
    };
    std::deque<Pending> outgoing;
    explicit Impl(Allocation a) : allocation(std::move(a)) {}
    ~Impl() {
        if (connected && easy) {
            size_t ignored = 0;
            const unsigned char close_code[2]{3, 232};
            (void)curl_ws_send(easy.get(), close_code, 2, &ignored, 0, CURLWS_CLOSE);
        }
        if (multi && easy)
            curl_multi_remove_handle(multi.get(), easy.get());
    }
    static size_t header(char *data, size_t size, size_t count, void *context) {
        auto &self = *static_cast<Impl *>(context);
        std::string line(data, size * count);
        auto colon = line.find(':');
        if (colon != std::string::npos) {
            auto name = line.substr(0, colon);
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char c) { return std::tolower(c); });
            auto value = line.substr(colon + 1);
            auto first = value.find_first_not_of(" \t\r\n");
            auto last = value.find_last_not_of(" \t\r\n");
            value = first == std::string::npos ? "" : value.substr(first, last - first + 1);
            if (name == "sec-websocket-protocol")
                self.subprotocol = value == "rpcn-relay.v1";
            if (name == "sec-websocket-extensions" && !value.empty())
                return 0;
        }
        return size * count;
    }
    void flush() {
        for (unsigned work = 0; work < 32 && !outgoing.empty(); ++work) {
            auto &item = outgoing.front();
            if (Clock::now() - item.created > 1s)
                throw std::runtime_error("Relay WSS send queue expired");
            size_t sent = 0;
            auto result = curl_ws_send(easy.get(), item.bytes.data() + item.offset,
                                       item.bytes.size() - item.offset, &sent, 0, item.flags);
            if (result == CURLE_AGAIN)
                break;
            require(result);
            item.offset += sent;
            if (item.offset == item.bytes.size())
                outgoing.pop_front();
            else
                break;
        }
    }
    void complete(Bytes b, std::vector<Datagram> &output) {
        if (!authenticated) {
            if (b != Bytes{'R', 'L', 'A', '1', 0})
                throw std::runtime_error("Relay WSS authentication rejected");
            authenticated = true;
            deadline = Clock::time_point::max();
            return;
        }
        if (b.size() < 36 || std::memcmp(b.data(), "RLD1", 4) ||
            member(std::span(b).subspan(14, 10)) != allocation.member ||
            number(std::span(b).subspan(32, 4)) != b.size() - 36)
            throw std::runtime_error("Invalid relay WSS datagram");
        output.push_back({member(std::span(b).subspan(4, 10)),
                          {b.begin() + 36, b.end()},
                          Clock::now(),
                          number(std::span(b).subspan(24, 8))});
    }
};
WssBinding::WssBinding(Allocation a, std::string ca) : impl_(std::make_unique<Impl>(std::move(a))) {
    auto &i = *impl_;
    if (!(i.allocation.endpoints.flags & 2) || i.allocation.ticket.size() != 32)
        throw std::runtime_error("Relay WSS unavailable");
    const auto *version = curl_version_info(CURLVERSION_NOW);
    if (!version || !(version->features & CURL_VERSION_ASYNCHDNS))
        throw std::runtime_error("Relay WSS requires cancellable asynchronous DNS support");
    auto init = curl_global_init(CURL_GLOBAL_DEFAULT);
    require(init);
    i.easy.reset(curl_easy_init());
    i.multi.reset(curl_multi_init());
    if (!i.easy || !i.multi)
        throw std::runtime_error("Cannot allocate relay WSS connection");
    auto *e = i.easy.get();
    require(curl_easy_setopt(e, CURLOPT_URL, i.allocation.endpoints.wss_url.c_str()));
    require(curl_easy_setopt(e, CURLOPT_PROTOCOLS_STR, "wss"));
    require(curl_easy_setopt(e, CURLOPT_REDIR_PROTOCOLS_STR, "wss"));
    require(curl_easy_setopt(e, CURLOPT_FOLLOWLOCATION, 0L));
    require(curl_easy_setopt(e, CURLOPT_PROXY, ""));
    require(curl_easy_setopt(e, CURLOPT_CONNECT_ONLY, 2L));
    require(curl_easy_setopt(e, CURLOPT_SSL_VERIFYPEER, 1L));
    require(curl_easy_setopt(e, CURLOPT_SSL_VERIFYHOST, 2L));
    require(curl_easy_setopt(e, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2));
    require(curl_easy_setopt(e, CURLOPT_NOSIGNAL, 1L));
    require(curl_easy_setopt(e, CURLOPT_CONNECTTIMEOUT_MS, 5000L));
    require(curl_easy_setopt(e, CURLOPT_TIMEOUT_MS, 5000L));
    require(curl_easy_setopt(e, CURLOPT_HEADERFUNCTION, Impl::header));
    require(curl_easy_setopt(e, CURLOPT_HEADERDATA, &i));
    i.headers.reset(curl_slist_append(nullptr, "Sec-WebSocket-Protocol: rpcn-relay.v1"));
    require(curl_easy_setopt(e, CURLOPT_HTTPHEADER, i.headers.get()));
    if (!ca.empty()) {
        curl_blob blob{ca.data(), ca.size(), CURL_BLOB_COPY};
        require(curl_easy_setopt(e, CURLOPT_CAINFO_BLOB, &blob));
    }
#ifdef _WIN32
    else
        require(curl_easy_setopt(e, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA)));
#else
    else
        for (const char *path : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                                 "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
                                 "/etc/ssl/ca-bundle.pem", "/etc/ssl/cert.pem"}) {
            std::error_code error;
            if (std::filesystem::is_regular_file(path, error)) {
                require(curl_easy_setopt(e, CURLOPT_CAINFO, path));
                break;
            }
        }
#endif
    if (curl_multi_add_handle(i.multi.get(), e) != CURLM_OK)
        throw std::runtime_error("Cannot start relay WSS connection");
}
WssBinding::~WssBinding() = default;
int64_t WssBinding::wait_socket() const {
    curl_socket_t socket = CURL_SOCKET_BAD;
    if (!impl_->easy || curl_easy_getinfo(impl_->easy.get(), CURLINFO_ACTIVESOCKET, &socket) != CURLE_OK ||
        socket == CURL_SOCKET_BAD)
        return -1;
    return static_cast<int64_t>(socket);
}
bool WssBinding::ready() const { return impl_->authenticated; }
bool WssBinding::send(Member target, std::span<const unsigned char> payload, uint64_t route_generation) {
    auto &i = *impl_;
    if (!ready() || payload.size() > 65507 || i.outgoing.size() >= 16)
        return false;
    Bytes b{'R', 'L', 'D', '1'};
    member(b, i.allocation.member);
    member(b, target);
    put(b, route_generation, 8);
    put(b, payload.size(), 4);
    b.insert(b.end(), payload.begin(), payload.end());
    i.outgoing.push_back({std::move(b), CURLWS_BINARY});
    return true;
}
std::vector<Datagram> WssBinding::pump() {
    auto &i = *impl_;
    std::vector<Datagram> output;
    if (Clock::now() > i.deadline || Clock::now() > i.pong_deadline)
        throw std::runtime_error("Relay WSS connection timed out");
    if (!i.connected) {
        int running = 0;
        if (curl_multi_perform(i.multi.get(), &running) != CURLM_OK)
            throw std::runtime_error("Relay WSS connect failed");
        int remaining = 0;
        while (auto *result = curl_multi_info_read(i.multi.get(), &remaining)) {
            if (result->msg != CURLMSG_DONE)
                continue;
            require(result->data.result);
            long status = 0;
            require(curl_easy_getinfo(i.easy.get(), CURLINFO_RESPONSE_CODE, &status));
            if (status != 101 || !i.subprotocol)
                throw std::runtime_error("Relay WSS upgrade rejected");
            i.connected = true;
            Bytes auth{'R', 'L', 'A', '1', 32, 0};
            auth.insert(auth.end(), i.allocation.ticket.begin(), i.allocation.ticket.end());
            i.allocation.ticket.clear();
            i.outgoing.push_back({std::move(auth), CURLWS_BINARY});
        }
        if (!i.connected)
            return output;
    }
    i.flush();
    for (unsigned work = 0; work < 64; ++work) {
        std::array<unsigned char, 4096> buffer{};
        size_t count = 0;
        const curl_ws_frame *meta = nullptr;
        auto result = curl_ws_recv(i.easy.get(), buffer.data(), buffer.size(), &count, &meta);
        if (result == CURLE_AGAIN)
            break;
        require(result);
        if (!meta || meta->bytesleft < 0 || meta->offset < 0)
            throw std::runtime_error("Invalid relay WSS frame metadata");
        if (meta->flags & CURLWS_CLOSE)
            throw std::runtime_error("Relay WSS closed");
        const bool control = (meta->flags & (CURLWS_PING | CURLWS_PONG)) != 0;
        auto &b = control ? i.control : i.message;
        const size_t limit = control ? 125 : maximum;
        if (count > limit - b.size() || static_cast<uint64_t>(meta->bytesleft) > limit - b.size() - count)
            throw std::runtime_error("Relay WSS message too large");
        if (!control && !(meta->flags & CURLWS_BINARY))
            throw std::runtime_error("Relay WSS requires binary messages");
        b.insert(b.end(), buffer.begin(), buffer.begin() + count);
        if (meta->bytesleft == 0 && control) {
            if ((meta->flags & CURLWS_PONG) && b == i.ping)
                i.pong_deadline = Clock::time_point::max();
            b.clear();
        } else if (meta->bytesleft == 0 && !(meta->flags & CURLWS_CONT)) {
            auto complete = std::move(b);
            b.clear();
            i.complete(std::move(complete), output);
        }
    }
    if (i.authenticated && i.pong_deadline == Clock::time_point::max() && Clock::now() - i.last_ping >= 5s) {
        i.ping.clear();
        put(i.ping, static_cast<uint64_t>(Clock::now().time_since_epoch().count()), 8);
        if (i.outgoing.size() >= 16)
            throw std::runtime_error("Relay WSS control queue full");
        i.outgoing.push_back({i.ping, CURLWS_PING});
        i.last_ping = Clock::now();
        i.pong_deadline = Clock::now() + 15s;
    }
    return output;
}
} // namespace tb::rpcn::relay
