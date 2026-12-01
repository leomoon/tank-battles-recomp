#pragma once

#include <cstdint>
#include <chrono>
#include <future>
#include <string>
#include <vector>

namespace tb::rpcn {

enum class State { offline, connecting, online };
enum class ConnectionError { none, account_in_use, unavailable };

struct Status {
    State state = State::offline;
    std::string npid;
    uint64_t user_id = 0;
    std::string endpoint;
    ConnectionError error = ConnectionError::none;
    uint16_t relay_capabilities = 0;
    std::string peer_host{};
};

enum class AccountAction { sign_in, create, request_reset, reset_password };

struct Reply {
    // A missing response indicates that the connection ended.
    std::vector<unsigned char> body;
};

enum class Request : uint16_t {
    relay_allocate=0x7000, relay_refresh=0x7001, relay_release=0x7002, relay_route=0x7003,
    add_friend = 8, remove_friend = 9, send_message = 29,
    server_list = 12, world_list = 13, create_room = 14, join_room = 15,
    leave_room = 16, search_room = 17, get_room_data = 20, set_room_data = 21,
    ping_room_owner = 25, send_room_message = 26,
    signaling_info = 27,
    record_score = 31, record_score_data = 32, score_data = 33,
    score_range = 34, score_npid = 36,
};

struct Notification {
    uint16_t command;
    std::vector<unsigned char> body;
};

std::future<Reply> submit(Request command, std::vector<unsigned char> body);
// Session-scoped, expiring requests for UI mutations. A queued request that
// reaches its deadline is discarded before it can change server state.
std::future<Reply> submit(Request command, std::vector<unsigned char> body, uint64_t generation,
                        std::chrono::steady_clock::time_point deadline);
std::vector<Notification> take_notifications();
std::vector<Notification> take_basic_notifications(uint64_t generation=0);
struct Friend { std::string npid; bool online=false; uint64_t timestamp=0; };
// Returned by value under the client lock. Each list is limited to 1024 entries.
// Generation changes on successful login; revision changes on visible updates
// and invalidation. An empty identity means no authenticated snapshot exists.
struct Relationships {
    std::string endpoint, npid;
    uint64_t user_id=0, generation=0, revision=0;
    std::vector<Friend> friends;
    std::vector<std::string> outgoing, incoming;
};
Relationships relationships();
uint64_t relationships_revision();
std::vector<Friend> friends();

bool start(const char* profile_path);
void retry_sign_in();
void stop();
bool enabled();
Status status();
// Snapshot of the selected server CA only, never account credentials.
std::string server_ca();
int account_command(const char* profile_path, AccountAction action);

}
