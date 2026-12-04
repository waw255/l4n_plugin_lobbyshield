#pragma once
#include <cstdint>

namespace lobbyscreening::probe_route {
// Reserve before JoinLobby: global LobbyEnter can precede its call result.
// Retired IDs still suppress late global enters; an explicit native join releases them.
void acquire(std::uint64_t lobby);
void release(std::uint64_t lobby);
bool owns(std::uint64_t lobby);
bool ignores_enter(std::uint64_t lobby);
void native_entry(std::uint64_t lobby);
}
