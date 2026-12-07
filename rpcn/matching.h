#pragma once
#include <cstdint>

namespace tb::rpcn {

void register_matching();
void reset_matching();
// Returns true once when the current lobby is being left or was closed.
bool pump_matching();
// Called by the Campaign entry UI before using the existing Create Game flow.
// A fresh session is bound to the active authenticated identity.
bool select_campaign(uint8_t chapter,uint8_t mission);

}
