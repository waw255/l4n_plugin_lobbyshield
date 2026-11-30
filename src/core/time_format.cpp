#include "core/time_format.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace lobbyscreening {
namespace {
std::atomic<int> zone{480};
bool calendar(std::int64_t seconds, std::tm& value, int& offset) {
    offset = zone.load();
    const __time64_t epoch = seconds;
    if (offset == system_time_zone) {
        if (_localtime64_s(&value, &epoch)) return false;
        auto utc = value;
        const auto shifted = _mkgmtime64(&utc);
        if (shifted == -1) return false;
        offset = static_cast<int>((shifted - seconds) / 60);
        return true;
    }
    const __time64_t adjusted = seconds + offset * 60LL;
    return _gmtime64_s(&value, &adjusted) == 0;
}
bool digits(const std::string& text, std::size_t start, int length, int& value) {
    if (start + length > text.size()) return false;
    value = 0;
    for (int i = 0; i < length; ++i) { const auto c = text[start + i]; if (c < '0' || c > '9') return false; value = value * 10 + c - '0'; }
    return true;
}
}
bool valid_time_zone(int offset) { return offset == system_time_zone || (offset >= -720 && offset <= 840); }
void set_time_zone(int offset) { if (valid_time_zone(offset)) zone.store(offset); }
int time_zone() { return zone.load(); }
std::optional<std::int64_t> parse_timestamp(const std::string& text) {
    if (text.size() < 19 || text[4] != '-' || text[7] != '-' || (text[10] != 'T' && text[10] != ' ') || text[13] != ':' || text[16] != ':') return {};
    int year, month, day, hour, minute, second;
    if (!digits(text,0,4,year) || !digits(text,5,2,month) || !digits(text,8,2,day) || !digits(text,11,2,hour) || !digits(text,14,2,minute) || !digits(text,17,2,second) ||
        year < 1970 || month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59) return {};
    std::tm date{}; date.tm_year = year - 1900; date.tm_mon = month - 1; date.tm_mday = day; date.tm_hour = hour; date.tm_min = minute; date.tm_sec = second;
    int offset = 0;
    if (text.size() == 19) {
        // Legacy map timestamps have no suffix and were written in the OS zone.
        date.tm_isdst = -1;
        const auto epoch = _mktime64(&date);
        if (epoch == -1 || date.tm_year != year - 1900 || date.tm_mon != month - 1 || date.tm_mday != day) return {};
        return epoch;
    }
    if (text.size() == 20 && text[19] == 'Z') {}
    else if (text.size() == 25 && (text[19] == '+' || text[19] == '-') && text[22] == ':') {
        int hours, minutes;
        if (!digits(text,20,2,hours) || !digits(text,23,2,minutes) || hours > 14 || minutes > 59 || (hours == 14 && minutes)) return {};
        offset = (hours * 60 + minutes) * (text[19] == '-' ? -1 : 1);
    } else return {};
    const auto epoch = _mkgmtime64(&date);
    if (epoch == -1 || date.tm_year != year - 1900 || date.tm_mon != month - 1 || date.tm_mday != day) return {};
    return epoch - offset * 60LL;
}
std::string timestamp_from_epoch(std::int64_t seconds) {
    std::tm date{}; int offset = 0; char text[48]{};
    if (!calendar(seconds,date,offset)) return {};
    std::snprintf(text,sizeof(text),"%04d-%02d-%02dT%02d:%02d:%02d%c%02d:%02d", date.tm_year+1900,date.tm_mon+1,date.tm_mday,date.tm_hour,date.tm_min,date.tm_sec,
        offset < 0 ? '-' : '+', std::abs(offset)/60,std::abs(offset)%60);
    return text;
}
std::string now_timestamp() {
    const auto now = static_cast<std::int64_t>(std::time(nullptr));
    const auto result = timestamp_from_epoch(now);
    if (!result.empty()) return result;
    // Preserve the previous UTC representation if local conversion is unavailable.
    const __time64_t epoch = now; std::tm date{}; char text[32]{};
    if (!_gmtime64_s(&date,&epoch)) std::strftime(text,sizeof(text),"%Y-%m-%dT%H:%M:%SZ",&date);
    return text;
}
std::string dynamic_time(const std::string& value, std::int64_t now) {
    const auto epoch = parse_timestamp(value); if (!epoch) return value;
    std::tm date{},today{}; int offset = 0;
    if (!calendar(*epoch,date,offset) || !calendar(now,today,offset)) return value;
    char text[64]{};
    if(date.tm_year==today.tm_year && date.tm_yday==today.tm_yday) std::strftime(text,sizeof(text),"%H:%M:%S",&date);
    else if(date.tm_year==today.tm_year && date.tm_mon==today.tm_mon && *epoch<=now)
        std::snprintf(text,sizeof(text),"%d天前-%02d号",today.tm_mday-date.tm_mday,date.tm_mday);
    else std::strftime(text,sizeof(text),date.tm_year==today.tm_year?"%mm%dd":"%Yy%mm",&date);
    return text;
}
std::string local_time_filename() {
    std::tm date{}; int offset = 0; char text[32]{};
    if (calendar(static_cast<std::int64_t>(std::time(nullptr)),date,offset)) std::strftime(text,sizeof(text),"%Y%m%d-%H%M%S",&date);
    return text;
}
}
