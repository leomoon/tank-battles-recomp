#pragma once
#include "matching.h"
#include "online_pause.h"

namespace tb::rpcn::online_pause {
// Supply the snapshot returned by active_room_membership(). This projection
// deliberately has no controller-slot argument: CPU actors cannot join a barrier.
inline bool bind_battle(Coordinator& coordinator,const RoomMembership& room,
                        uint64_t nonce,uint32_t round,uint32_t roster_revision) {
    if(room.campaign)return false; // Campaign retains its existing coordinator.
    return coordinator.begin({nonce,room.room,round,roster_revision,room.owner},room.local,room.members);
}
}
