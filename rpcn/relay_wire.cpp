#include "relay_wire.h"
#include <algorithm>
#include <limits>
#include <memory>
#include <openssl/evp.h>
#include <stdexcept>
namespace tb::rpcn::relay {
namespace {
[[noreturn]] void invalid() { throw std::runtime_error("Invalid RPCN relay frame"); }
struct Reader {
    std::span<const unsigned char> b;
    uint64_t num(size_t n) {
        auto v = take(n);
        uint64_t result = 0;
        for (size_t i = 0; i < n; ++i)
            result |= uint64_t(v[i]) << (8 * i);
        return result;
    }
    std::span<const unsigned char> take(size_t n) {
        if (n > b.size())
            invalid();
        auto v = b.first(n);
        b = b.subspan(n);
        return v;
    }
    template <size_t N> std::array<unsigned char, N> array() {
        std::array<unsigned char, N> a;
        auto v = take(N);
        std::copy(v.begin(), v.end(), a.begin());
        return a;
    }
    std::string str(size_t cap) {
        auto n = num(2);
        if (n > cap)
            invalid();
        auto v = take(n);
        if (std::any_of(v.begin(), v.end(), [](auto c) { return c < 33 || c > 126; }))
            invalid();
        return {v.begin(), v.end()};
    }
    void end() {
        if (!b.empty())
            invalid();
    }
};
void put(Bytes &b, uint64_t v, size_t n) {
    for (size_t i = 0; i < n; ++i)
        b.push_back(v >> (8 * i));
}
Endpoints read_endpoints(Reader &r) {
    Endpoints e;
    e.flags = r.num(2);
    e.udp_host = r.str(253);
    e.udp_port = r.num(2);
    e.wss_url = r.str(2048);
    if (!e.flags || (e.flags & ~3))
        invalid();
    if (e.flags & 1) {
        if (e.udp_host.empty() || !e.udp_port || e.udp_host == "0.0.0.0" || e.udp_host == "::" ||
            e.udp_host.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:") != std::string::npos)
            invalid();
    } else if (!e.udp_host.empty() || e.udp_port)
        invalid();
    if (e.flags & 2) {
        const auto slash = e.wss_url.find('/', 6);
        if (!e.wss_url.starts_with("wss://") || slash == std::string::npos || slash == 6 ||
            e.wss_url.find_first_of("@?#\\") != std::string::npos)
            invalid();
    } else if (!e.wss_url.empty())
        invalid();
    return e;
}
Bytes crypt(const Allocation &a, bool upstream, bool encrypt, std::span<const unsigned char> header,
            std::span<const unsigned char> input, std::span<const unsigned char> tag = {}) {
    const auto &key = upstream ? a.up : a.down;
    const auto &prefix = upstream ? a.up_prefix : a.down_prefix;
    std::array<unsigned char, 12> nonce{};
    std::copy(prefix.begin(), prefix.end(), nonce.begin());
    std::copy_n(header.begin() + 40, 8, nonce.begin() + 4);
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                        EVP_CIPHER_CTX_free);
    if (!ctx)
        invalid();
    int n = 0, total = 0;
    Bytes output(input.size() + 16);
    if (EVP_CipherInit_ex(ctx.get(), EVP_chacha20_poly1305(), nullptr, key.data(), nonce.data(), encrypt) !=
            1 ||
        EVP_CipherUpdate(ctx.get(), nullptr, &n, header.data(), header.size()) != 1 ||
        EVP_CipherUpdate(ctx.get(), output.data(), &n, input.data(), input.size()) != 1)
        invalid();
    total = n;
    if (!encrypt && (tag.size() != 16 || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, 16,
                                                             const_cast<unsigned char *>(tag.data())) != 1))
        invalid();
    if (EVP_CipherFinal_ex(ctx.get(), output.data() + total, &n) != 1)
        invalid();
    total += n;
    output.resize(total + (encrypt ? 16 : 0));
    if (encrypt && EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_GET_TAG, 16, output.data() + total) != 1)
        invalid();
    return output;
}
} // namespace
uint16_t greeting(std::span<const unsigned char> b, bool negotiated) {
    Reader r{b};
    if (r.num(4) != 34)
        invalid();
    if (!negotiated) {
        r.end();
        return 0;
    }
    auto magic = r.take(4);
    if (!std::equal(magic.begin(), magic.end(), "RLY1") || r.num(2) != 1)
        invalid();
    auto flags = r.num(2);
    if (!flags || (flags & ~3))
        invalid();
    r.end();
    return flags;
}
Endpoints endpoints(std::span<const unsigned char> b) {
    Reader r{b};
    auto result = read_endpoints(r);
    r.end();
    return result;
}
Allocation allocation(std::span<const unsigned char> b) {
    Reader r{b};
    if (r.num(1))
        invalid();
    Allocation a;
    a.id = r.array<16>();
    a.epoch = r.array<16>();
    a.login = r.num(8);
    a.member.id = r.num(2);
    a.member.generation = r.num(8);
    a.lifetime = r.num(4);
    a.max_guest = r.num(4);
    a.max_udp = r.num(2);
    auto flags = r.num(2);
    a.endpoints = read_endpoints(r);
    if (flags != a.endpoints.flags || a.lifetime < 10 || a.lifetime > 3600 || !a.member.id ||
        !a.member.generation || a.max_guest > 65507 || !a.max_guest || a.max_udp < 74 || a.max_udp > 1200)
        invalid();
    a.up = r.array<32>();
    a.down = r.array<32>();
    a.up_prefix = r.array<4>();
    a.down_prefix = r.array<4>();
    auto size = r.num(2);
    if (size > 512)
        invalid();
    auto ticket = r.take(size);
    a.ticket.assign(ticket.begin(), ticket.end());
    r.end();
    return a;
}
Ready peer_ready(std::span<const unsigned char> b) {
    Reader r{b};
    Ready ready;
    ready.allocation = r.array<16>();
    ready.epoch = r.array<16>();
    ready.peer.id = r.num(2);
    ready.peer.generation = r.num(8);
    ready.route_generation = r.num(8);
    ready.npid = r.str(16);
    r.end();
    if (!ready.peer.id || !ready.peer.generation || !ready.route_generation || ready.npid.empty() ||
        ready.npid.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
            std::string::npos)
        invalid();
    return ready;
}
Bytes allocation_identity(const Allocation &a) {
    Bytes b(a.id.begin(), a.id.end());
    b.insert(b.end(), a.epoch.begin(), a.epoch.end());
    return b;
}
Bytes seal(const Allocation &a, bool upstream, const Frame &f) {
    Bytes plaintext;
    if (f.kind == 3)
        put(plaintext, f.route_generation, 8);
    plaintext.insert(plaintext.end(), f.payload.begin(), f.payload.end());
    if (f.kind < 1 || f.kind > 8 || plaintext.size() > 1126)
        invalid();
    Bytes b{'R', 'L', 'Y', '1', 1, f.kind};
    put(b, plaintext.size(), 2);
    auto id = allocation_identity(a);
    b.insert(b.end(), id.begin(), id.end());
    put(b, f.seq, 8);
    put(b, f.member.id, 2);
    put(b, f.member.generation, 8);
    auto data = crypt(a, upstream, true, b, plaintext);
    b.insert(b.end(), data.begin(), data.end());
    return b;
}
Frame open(const Allocation &a, bool upstream, std::span<const unsigned char> b) {
    if (b.size() < 74 || b.size() > 1200)
        invalid();
    Reader r{b};
    auto magic = r.take(4);
    if (!std::equal(magic.begin(), magic.end(), "RLY1") || r.num(1) != 1)
        invalid();
    Frame f;
    f.kind = r.num(1);
    auto n = r.num(2);
    if (f.kind < 1 || f.kind > 8 || n + 74 != b.size() || r.array<16>() != a.id || r.array<16>() != a.epoch)
        invalid();
    f.seq = r.num(8);
    f.member.id = r.num(2);
    f.member.generation = r.num(8);
    auto data = r.take(n);
    auto tag = r.take(16);
    f.payload = crypt(a, upstream, false, b.first(58), data, tag);
    if (f.kind == 3) {
        Reader decoded{f.payload};
        f.route_generation = decoded.num(8);
        f.payload = {decoded.b.begin(), decoded.b.end()};
    }
    return f;
}
bool ReplayWindow::accept(uint64_t n) {
    if (!(low_ | high_)) {
        highest_ = n;
        low_ = 1;
        return true;
    }
    if (n > highest_) {
        auto d = n - highest_;
        if (d >= 128) {
            low_ = 1;
            high_ = 0;
        } else if (d >= 64) {
            high_ = low_ << (d - 64);
            low_ = 1;
        } else {
            high_ = (high_ << d) | (low_ >> (64 - d));
            low_ = (low_ << d) | 1;
        }
        highest_ = n;
        return true;
    }
    auto d = highest_ - n;
    if (d >= 128)
        return false;
    auto &part = d < 64 ? low_ : high_;
    auto bit = uint64_t(1) << (d % 64);
    if (part & bit)
        return false;
    part |= bit;
    return true;
}
} // namespace tb::rpcn::relay
