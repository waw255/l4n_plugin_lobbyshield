#include "steam/l4d2_protocol.h"
#include <charconv>
#include <cmath>
#include <cstring>
#include <set>

namespace lobbyscreening {
namespace {
std::string folded(std::string value) {
    for (auto& ch : value) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    return value;
}
}
const std::string* L4d2SessionMessage::find(const char* path) const {
    for (const auto& field : fields) if (folded(field.first) == folded(path)) return &field.second;
    return nullptr;
}
namespace {
constexpr std::size_t packet_limit = 4096;
void number(std::vector<std::uint8_t>& out, std::uint64_t value, unsigned bytes) {
    for (unsigned i = bytes; i; --i) out.push_back(static_cast<std::uint8_t>(value >> ((i - 1) * 8)));
}
void text(std::vector<std::uint8_t>& out, const std::string& value) {
    out.insert(out.end(), value.begin(), value.end()); out.push_back(0);
}
void key(std::vector<std::uint8_t>& out, std::uint8_t type, const char* name) {
    out.push_back(type); text(out, name);
}
void integer(std::vector<std::uint8_t>& out, const char* name, std::uint64_t value, unsigned bytes = 4) {
    key(out, bytes == 8 ? 7 : 2, name); number(out, value, bytes);
}
void string(std::vector<std::uint8_t>& out, const char* name, const std::string& value) {
    key(out, 1, name); text(out, value);
}
struct Reader {
    const std::uint8_t* data;
    std::size_t size, cursor = 0, nodes = 0;
    std::uint64_t number(unsigned count) {
        if (count > size - cursor) throw "截断的数值";
        std::uint64_t result = 0;
        for (unsigned i = 0; i < count; ++i) result = (result << 8) | data[cursor++];
        return result;
    }
    std::string text(std::size_t limit) {
        const auto start = cursor;
        while (cursor < size && data[cursor] && cursor - start <= limit) ++cursor;
        if (cursor == size || cursor - start > limit) throw "无效或过长的字符串";
        std::string result(reinterpret_cast<const char*>(data + start), cursor - start); ++cursor;
        return result;
    }
    void children(L4d2SessionMessage& out, const std::string& path, unsigned depth) {
        if (depth > 24) throw "嵌套过深";
        std::set<std::string> names;
        while (cursor < size) {
            const auto type = number(1);
            if (type == 11) return;
            if (++nodes > 512) throw "字段过多";
            auto name = text(255);
            if (name.empty() || name.find('/') != std::string::npos || !names.insert(folded(name)).second) throw "无效或重复的字段";
            const auto full = path.empty() ? name : path + '/' + name;
            if (full.size() > 1024) throw "字段路径过长";
            if (!type) { out.objects.push_back(full); children(out, full, depth + 1); continue; }
            std::string value;
            switch (type) {
            case 1: value = text(2048); break;
            case 2: value = std::to_string(static_cast<std::int32_t>(number(4))); break;
            case 3: {
                const auto bits = static_cast<std::uint32_t>(number(4)); float f = 0;
                std::memcpy(&f, &bits, sizeof(f));
                if (!std::isfinite(f)) throw "无效的浮点数";
                value = std::to_string(f); break;
            }
            case 4: value = std::to_string(number(4)); break; // Display only; never dereference remote pointers.
            case 5: {
                const auto length = number(2);
                if (length > 1024 || length > (size - cursor) / 2) throw "无效的宽字符串";
                for (std::size_t i = 0; i < length; ++i) {
                    auto cp = static_cast<std::uint32_t>(number(2));
                    if (cp >= 0xd800 && cp <= 0xdbff) {
                        if (++i == length) throw "截断的代理对";
                        const auto low = number(2);
                        if (low < 0xdc00 || low > 0xdfff) throw "无效的代理对";
                        cp = 0x10000 + ((cp - 0xd800) << 10) + static_cast<std::uint32_t>(low - 0xdc00);
                    } else if (cp >= 0xdc00 && cp <= 0xdfff) throw "无效的代理对";
                    if (cp < 0x80) value += static_cast<char>(cp);
                    else {
                        if (cp >= 0x10000) value += static_cast<char>(0xf0 | (cp >> 18));
                        if (cp >= 0x800) value += static_cast<char>((cp >= 0x10000 ? 0x80 : 0xe0) | ((cp >> 12) & 0x3f));
                        value += static_cast<char>((cp >= 0x800 ? 0x80 : 0xc0) | ((cp >> 6) & 0x3f));
                        value += static_cast<char>(0x80 | (cp & 0x3f));
                    }
                }
                break;
            }
            case 6: value = std::to_string(number(4)); break;
            case 7: value = std::to_string(number(8)); break;
            default: throw "不支持的字段类型";
            }
            out.fields.emplace_back(full, std::move(value));
        }
        throw "缺少结束标记";
    }
};
}
bool make_l4d2_join_request(const L4d2JoinProfile& profile, std::uint64_t user,
                           const std::string& name, std::vector<std::uint8_t>& packet, std::string& error) {
    packet.clear(); error.clear();
    if (!profile.version || !user || profile.title_update.size() > 64 ||
        profile.title_update.find('\0') != std::string::npos || name.size() > 255 || name.find('\0') != std::string::npos) {
        error = "本机 L4D2 握手身份无效。"; return false;
    }
    number(packet, profile.version, 4);
    key(packet, 0, "SysSession::RequestJoinData"); integer(packet, "id", user, 8);
    key(packet, 0, "Settings"); key(packet, 0, "Members");
    integer(packet, "numMachines", 1); integer(packet, "numPlayers", 1); integer(packet, "numSlots", 1);
    key(packet, 0, "machine0"); integer(packet, "id", user, 8); integer(packet, "numPlayers", 1);
    integer(packet, "dlcmask", profile.dlc_mask, 8); string(packet, "tuver", profile.title_update); integer(packet, "ping", 0);
    key(packet, 0, "player0"); integer(packet, "xuid", user, 8); string(packet, "name", name);
    // The optional per-game skill/avatar fields are not admission evidence.
    for (int i = 0; i < 6; ++i) packet.push_back(11);
    return true;
}
bool parse_l4d2_message(const void* data, std::size_t size, std::uint32_t version,
                        L4d2SessionMessage& message, std::string& error) {
    message = {}; error.clear();
    if (!data || size < 7 || size > packet_limit || !version) { error = "无效的 L4D2 消息长度。"; return false; }
    try {
        Reader reader{static_cast<const std::uint8_t*>(data), size};
        if (reader.number(4) != version) throw "客户端版本不匹配";
        if (reader.number(1) != 0) throw "根节点不是对象";
        L4d2SessionMessage result; result.name = reader.text(127);
        if (result.name != "SysSession::ReplyJoinData" && result.name != "SysSession::OnUpdate") throw "非入厅响应或更新消息";
        reader.children(result, "", 0);
        if (reader.number(1) != 11 || reader.cursor != size) throw "无效的消息尾部";
        if (const auto* id = result.find("id")) {
            const auto parsed = std::from_chars(id->data(), id->data() + id->size(), result.recipient);
            if (parsed.ec != std::errc{} || parsed.ptr != id->data() + id->size()) throw "无效的接收者";
        }
        if (const auto* value = result.find("error")) result.error = *value;
        message = std::move(result); return true;
    } catch (const char* reason) { error = std::string("L4D2 消息：") + reason; return false; }
}
}
