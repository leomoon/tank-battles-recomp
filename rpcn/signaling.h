#pragma once
#include <chrono>
#include <string>
#include <vector>
namespace tb::rpcn {
void register_signaling();
void reset_signaling();
void pump_signaling();
struct SignalingFailure {std::string peer;std::chrono::steady_clock::time_point began;};
std::vector<SignalingFailure> take_signaling_failures();
}
