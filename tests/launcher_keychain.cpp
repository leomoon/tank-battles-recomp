// macOS Keychain round trip through the launcher's credential interface, using
// a throwaway server/user id that is removed afterwards.
#include "launcher/platform.h"
#include <cassert>
#include <cstdio>

int main() {
    using namespace tb::launcher;
    const std::string id = "keychain-test.invalid/rpcn-fixture-user";
    assert(credential_store_available());
    forget_password(id);
    assert(!load_password(id));
    assert(store_password(id, "first"));
    assert(load_password(id) == std::optional<std::string>("first"));
    assert(store_password(id, "second"));                       // a changed password replaces the old one
    assert(load_password(id) == std::optional<std::string>("second"));
    const std::string other = "keychain-test.invalid/other-user";
    assert(!load_password(other));                              // scoped by server and user
    forget_password(id);
    assert(!load_password(id));
    puts("PASS: Keychain stores, replaces, scopes and forgets passwords");
    return 0;
}
