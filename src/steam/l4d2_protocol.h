#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace lobbyscreening {
// Local, read-only title settings. No native session is created for the lab.
struct L4d2JoinProfile {
    std::uint32_t version = 0;
    std::uint64_t dlc_mask = 0;
    std::string title_update;
};
struct L4d2SessionMessage {
    std::string name, error;
    std::uint64_t recipient = 0;
    std::vector<std::pair<std::string, std::string>> fields;
    std::vector<std::string> objects;
    const std::string* find(const char* path) const;
};
// L4D2 uses network byte order, a title-version prefix and KV end marker 11.
// Packet sizes, nesting, node counts and strings are bounded before allocation.
bool make_l4d2_join_request(const L4d2JoinProfile& profile, std::uint64_t user,
                           const std::string& name, std::vector<std::uint8_t>& packet, std::string& error);
bool parse_l4d2_message(const void* data, std::size_t size, std::uint32_t version,
                        L4d2SessionMessage& message, std::string& error);
}
