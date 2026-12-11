#pragma once
#include <cstdint>
#include <optional>
#include <vector>
#include "campaign_session.h"
#include <string_view>

namespace tb::rpcn {

void register_matching();
void reset_matching();
// Returns true once when the current lobby is being left or was closed.
bool pump_matching();
struct RoomMembership {
    uint64_t room=0;
    uint16_t owner=0,local=0;
    std::vector<uint16_t> members;
    std::optional<campaign::Descriptor> campaign;
};
// A copy of the authenticated Matching2 roster. Ambiguous contexts return none.
std::optional<RoomMembership> active_room_membership();
bool prepare_campaign_offer(const campaign::Descriptor& intent);
std::optional<campaign::Descriptor> current_campaign_offer();
void cancel_campaign_offer();
bool expect_campaign_invitation(const campaign::Descriptor&,std::string_view sender);

}
