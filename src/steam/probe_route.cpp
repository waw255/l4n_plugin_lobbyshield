#include "steam/probe_route.h"
#include <deque>
#include <mutex>
#include <set>

namespace lobbyscreening::probe_route {
namespace {
std::mutex mutex;
std::set<std::uint64_t> reserved;
std::deque<std::uint64_t> retired;
}
void acquire(std::uint64_t lobby) {
    std::lock_guard<std::mutex> lock(mutex);
    reserved.insert(lobby);
}
void release(std::uint64_t lobby) {
    std::lock_guard<std::mutex> lock(mutex);
    reserved.erase(lobby);
    retired.push_back(lobby);
    if (retired.size() > 64) retired.pop_front();
}
bool owns(std::uint64_t lobby) {
    std::lock_guard<std::mutex> lock(mutex);
    return reserved.count(lobby) != 0;
}
bool ignores_enter(std::uint64_t lobby) {
    std::lock_guard<std::mutex> lock(mutex);
    if (reserved.count(lobby)) return true;
    for (const auto id : retired) if (id == lobby) return true;
    return false;
}
void native_entry(std::uint64_t lobby) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!reserved.count(lobby))
        for (auto it = retired.begin(); it != retired.end();)
            if (*it == lobby) it = retired.erase(it); else ++it;
}
}
