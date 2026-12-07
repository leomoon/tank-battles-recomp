#pragma once
#include <atomic>

namespace tb::rpcn::campaign {
// The title executable owns menu traversal and guest calls. Game-free runtime
// consumers leave this unset and keep the usual Friends shortcut behavior.
using UiShortcut = bool (*)();
inline std::atomic<UiShortcut> ui_shortcut{nullptr};
inline std::atomic<UiShortcut> ui_guest_input{nullptr};
using UiInviteFailure = void (*)();
inline std::atomic<UiInviteFailure> ui_invite_failed{nullptr};
inline void invitation_failed() {
    const auto notify=ui_invite_failed.load(std::memory_order_acquire);
    if (notify) notify();
}
inline bool capture_guest_level_input() {
    const auto capture=ui_guest_input.load(std::memory_order_acquire);
    return capture && capture();
}
inline bool claim_ui_shortcut() {
    const auto route=ui_shortcut.load(std::memory_order_acquire);
    return route && route();
}
}
