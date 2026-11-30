#include "core/time_format.h"
#include <cassert>
#include <iostream>
using namespace lobbyscreening;
int main() {
    assert(valid_time_zone(480) && valid_time_zone(system_time_zone) && !valid_time_zone(900));
    const auto epoch=parse_timestamp("2026-11-28T12:30:45Z"); assert(epoch);
    assert(parse_timestamp("2026-11-28T20:30:45+08:00")==epoch);
    assert(parse_timestamp("2026-11-28T07:30:45-05:00")==epoch);
    assert(!parse_timestamp("2026-02-30T12:00:00Z") && !parse_timestamp("2026-11-28T99:00:00Z") && !parse_timestamp("2026-11-28T12:00:00+15:00"));
    set_time_zone(480);
    assert(dynamic_time("2026-11-28T12:30:45Z",*epoch)=="20:30:45");
    assert(dynamic_time("2026-11-28T12:30:45Z",*epoch+86399)=="1天前-28号");
    assert(dynamic_time("2026-11-28T12:30:45Z",*epoch+86400)=="1天前-28号");
    assert(dynamic_time("2025-04-28T12:30:45Z",*epoch)=="2025y04m");
    assert(dynamic_time("2026-10-28T12:30:45Z",*epoch)=="10m28d");
    assert(dynamic_time("2026-11-23T12:30:45Z",*epoch)=="5天前-23号");
    assert(dynamic_time("2026-11-28T15:59:59Z",*parse_timestamp("2026-11-28T16:00:00Z"))=="1天前-28号");
    assert(dynamic_time("2025-12-31T15:59:59Z",*parse_timestamp("2025-12-31T16:00:00Z"))=="2025y12m");
    assert(timestamp_from_epoch(*epoch)=="2026-11-28T20:30:45+08:00");
    set_time_zone(330); assert(dynamic_time("2026-11-28T12:30:45Z",*epoch)=="18:00:45");
    set_time_zone(0); assert(dynamic_time("2026-11-28T20:30:45+08:00",*epoch)=="12:30:45");
    set_time_zone(system_time_zone); assert(parse_timestamp(timestamp_from_epoch(*epoch))==epoch);
    assert(parse_timestamp(now_timestamp()) && !local_time_filename().empty());
    assert(dynamic_time("未提供",*epoch)=="未提供");
    set_time_zone(9999); assert(time_zone()==system_time_zone);
    set_time_zone(480);
    std::cout<<"Local zones, offsets, legacy UTC, compact age boundaries, invalid dates and fallback passed\n";
}
