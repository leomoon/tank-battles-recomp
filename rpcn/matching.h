#pragma once
#include <cstdint>
#include <optional>
#include <vector>
#include "campaign_session.h"
#include "online_pause_transport.h"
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
    std::vector<std::pair<uint16_t,uint64_t>> pause_capabilities;
};
// A copy of the authenticated Matching2 roster. Ambiguous contexts return none.
std::optional<RoomMembership> active_room_membership();
bool open_online_pause_channel(const online_pause::Binding&);
void close_online_pause_channel(uint64_t room);
// Fail a negotiated Battle round through the native room-closure callback.
bool fail_online_pause_channel(uint64_t room);
online_pause::Queued queue_online_pause_record(uint64_t room,const online_pause::Record&,bool retry=false);
std::vector<online_pause::Received> take_online_pause_records(uint64_t room);
std::vector<online_pause::SendResult> take_online_pause_results(uint64_t room);
bool prepare_campaign_offer(const campaign::Descriptor& intent);
std::optional<campaign::Descriptor> current_campaign_offer();
void cancel_campaign_offer();
bool expect_campaign_invitation(const campaign::Descriptor&,std::string_view sender);

struct CampaignPauseRequest {
    uint64_t session=0;
    uint32_t attempt=0,serial=0;
    uint16_t sender=0;
    bool paused=false;
};
bool send_campaign_pause_request(uint64_t room,const CampaignPauseRequest&);
std::vector<CampaignPauseRequest> take_campaign_pause_requests(uint64_t room);
struct CampaignReadyMessage {uint16_t sender;campaign::ReadyReport report;};
bool send_campaign_ready(uint64_t room,const campaign::ReadyReport&);
std::vector<CampaignReadyMessage> take_campaign_ready(uint64_t room);
struct CampaignControlMessage {uint16_t sender;campaign::Commit commit;};
bool send_campaign_control(uint64_t room,const campaign::Commit&);
std::vector<CampaignControlMessage> take_campaign_control(uint64_t room);

}
