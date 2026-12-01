#pragma once
#include <filesystem>
#include <utility>

namespace tb::portable {
// Keep mutable player files beside a signed macOS app. The .data suffix
// pairs each app with its own portable data, even when several share a folder.
inline std::filesystem::path data_directory(std::filesystem::path executable_directory) {
    for (auto path = executable_directory; !path.empty();) {
        if (path.extension() == ".app")
            return path.parent_path() / (path.stem().string() + ".data");
        auto parent = path.parent_path();
        if (parent == path) break;
        path = std::move(parent);
    }
    return executable_directory;
}
} // namespace tb::portable
