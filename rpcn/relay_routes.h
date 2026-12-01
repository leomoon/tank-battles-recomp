#pragma once
#include "peer_udp.h"
#include "relay_wire.h"
#include <map>
#include <optional>
namespace tb::rpcn::relay {
// Serialized by its caller. Logical identities never become physical targets.
class Routes {
    struct Entry {
        Member member;
        PeerAddress logical;
    };
    std::map<std::string, Entry> peers_;

  public:
    static bool synthetic(PeerAddress a) { return a.ip[0] == 198 && (a.ip[1] == 18 || a.ip[1] == 19); }
    std::optional<PeerAddress> install(std::string npid, Member member) {
        if (!member.id || !member.generation || npid.empty() || peers_.size() >= 64)
            return {};
        if (auto it = peers_.find(npid); it != peers_.end())
            return it->second.member == member ? std::optional(it->second.logical) : std::nullopt;
        for (const auto &[_, entry] : peers_)
            if (entry.member.id == member.id)
                return {};
        PeerAddress logical{
            {198, 18, static_cast<unsigned char>(member.id >> 8), static_cast<unsigned char>(member.id)},
            3658};
        peers_.emplace(std::move(npid), Entry{member, logical});
        return logical;
    }
    std::optional<Member> resolve(PeerAddress address) const {
        for (const auto &[_, e] : peers_)
            if (e.logical == address)
                return e.member;
        return {};
    }
    std::optional<PeerAddress> address(Member member) const {
        for (const auto &[_, e] : peers_)
            if (e.member == member)
                return e.logical;
        return {};
    }
    std::optional<PeerAddress> named(const std::string &npid) const {
        auto it = peers_.find(npid);
        return it == peers_.end() ? std::nullopt : std::optional(it->second.logical);
    }
    std::optional<std::string> erase_member(Member member) {
        for (auto it = peers_.begin(); it != peers_.end(); ++it)
            if (it->second.member == member) {
                auto name = it->first;
                peers_.erase(it);
                return name;
            }
        return {};
    }
    void erase(const std::string &npid) { peers_.erase(npid); }
    void clear() { peers_.clear(); }
};
} // namespace tb::rpcn::relay
