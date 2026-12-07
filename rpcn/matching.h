#pragma once
#include "campaign_flow.h"
#include <cstdint>

namespace tb::rpcn {

void register_matching();
void reset_matching();
// Returns true once when the current lobby is being left or was closed.
bool pump_matching();
// Called by the Campaign entry UI before using the existing Create Game flow.
// A fresh session is bound to the active authenticated identity.
bool select_campaign(uint8_t chapter,uint8_t mission);
void campaign_begin_round(uint32_t round,uint8_t chapter,uint8_t mission);
// Wait for the host's acknowledged final timer before applying Campaign rewards.
bool campaign_final_time(uint32_t& remaining_bits);
bool campaign_briefing_ready(bool confirmed);
// Additional Campaign mission choices, carried by stock Matching2 messages.
bool campaign_offer_mission(campaign::MissionPhase phase,uint8_t chapter,uint8_t mission,
                            bool commit=false,bool terminal=false);
std::optional<campaign::MissionChange> campaign_mission_choice(campaign::MissionPhase phase);
bool campaign_apply_mission(campaign::MissionPhase phase,uint32_t sequence,bool confirm=false);
std::optional<campaign::MissionChange> campaign_committed_mission(campaign::MissionPhase phase);
bool campaign_pause(bool local_menu);
bool campaign_control_failed();

}
