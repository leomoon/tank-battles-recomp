#pragma once
#include "client.h"
#include "campaign_session.h"
#include <optional>
#include <span>

namespace tb::rpcn {
struct BasicMessage {
    std::string communication_id, sender, subject, body;
    uint64_t id=0;
    uint16_t type=3, subtype=0;
    uint32_t features=0;
    std::vector<unsigned char> data;
    std::optional<campaign::Descriptor> campaign;
};
std::vector<unsigned char> encode_basic_message(const BasicMessage&, const std::vector<std::string>& recipients);
BasicMessage decode_basic_notification(std::span<const unsigned char>);
// Last fresh port-zero Start state after invitation/friends input capture.
// Reading it neither polls the device nor consumes its report.
bool local_start_held();
void register_basic();
void pump_basic(bool system_dialog=false,bool room_exited=false);
void reset_basic();
// Runs on the title pump. Claim the shortcut only in an eligible Campaign
// selector; returning false preserves the existing Friends behavior.
using CampaignShortcut=bool(*)();
void campaign_shortcut(CampaignShortcut);
using CampaignAttachment=bool(*)(BasicMessage&);
void campaign_attachment(CampaignAttachment);
using CampaignInviteResult=void(*)(int32_t);
void campaign_invite_result(CampaignInviteResult);
}
