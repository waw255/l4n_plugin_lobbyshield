#include "maps/installed_maps.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <charconv>
#include <vector>

namespace lobbyscreening {
namespace {
std::string lower(std::string text) {
    for (char& ch : text) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return text;
}
struct Node { std::string key, value; std::vector<Node> children; };
class Parser {
public:
    explicit Parser(const std::string& text) : text_(text) {
        if (text_.compare(0, 3, "\xef\xbb\xbf") == 0) position_ = 3;
    }
    bool header(std::vector<Node>& nodes) {
        std::string root;
        if (!token(root) || lower(root) != "mission" || !skip() || position_ >= text_.size() || text_[position_++] != '{') return false;
        while (skip() && position_ < text_.size()) {
            if (text_[position_] == '}') { ++position_; return true; }
            if (++count_ > 10000) return false;
            Node node;
            if (!token(node.key) || node.key.empty() || !skip() || position_ >= text_.size()) return false;
            if (text_[position_] == '{') {
                // Campaign identity is independent of the chapter/mode tree. Some shipped
                // addons have a valid header but a missing closing brace in their modes.
                if (lower(node.key) == "modes") return true;
                ++position_;
                if (!parse(node.children, 1)) return false;
            } else if (!token(node.value)) return false;
            nodes.push_back(std::move(node));
        }
        return false;
    }
    bool parse(std::vector<Node>& nodes, int depth = 0) {
        if (depth > 16) return false;
        while (skip() && position_ < text_.size()) {
            if (text_[position_] == '}') { if (depth == 0) return false; ++position_; return true; }
            if (++count_ > 10000) return false;
            Node node;
            if (!token(node.key) || node.key.empty() || !skip() || position_ >= text_.size()) return false;
            if (text_[position_] == '{') {
                ++position_;
                if (!parse(node.children, depth + 1)) { nodes.push_back(std::move(node)); return false; }
            }
            else if (!token(node.value)) return false;
            nodes.push_back(std::move(node));
        }
        return depth == 0;
    }
private:
    bool skip() {
        while (position_ < text_.size()) {
            if (std::isspace(static_cast<unsigned char>(text_[position_]))) { ++position_; continue; }
            if (text_[position_] == '/' && position_ + 1 < text_.size() && text_[position_ + 1] == '/') {
                const auto end = text_.find('\n', position_ + 2);
                position_ = end == std::string::npos ? text_.size() : end + 1;
                continue;
            }
            break;
        }
        return true;
    }
    bool token(std::string& result) {
        skip();
        if (position_ == text_.size()) return false;
        const bool quoted = text_[position_] == '"';
        if (quoted) ++position_;
        while (position_ < text_.size()) {
            char ch = text_[position_++];
            if (ch == '\0') return false;
            if (quoted && ch == '"') return true;
            if (!quoted && (std::isspace(static_cast<unsigned char>(ch)) || ch == '{' || ch == '}')) { --position_; return !result.empty(); }
            if (quoted && ch == '\\' && position_ < text_.size() && (text_[position_] == '"' || text_[position_] == '\\')) ch = text_[position_++];
            if (result.size() >= 4096) return false;
            result.push_back(ch);
        }
        return !quoted && !result.empty();
    }
    const std::string& text_;
    std::size_t position_ = 0, count_ = 0;
};
const Node* find(const std::vector<Node>& nodes, const char* key) {
    const auto found = std::find_if(nodes.begin(), nodes.end(), [key](const Node& node) { return lower(node.key) == key; });
    return found == nodes.end() ? nullptr : &*found;
}
std::uint32_t u32(const unsigned char* bytes) {
    return bytes[0] | (static_cast<std::uint32_t>(bytes[1]) << 8) | (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
}
std::uint16_t u16(const unsigned char* bytes) { return static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8)); }
bool string(const std::vector<unsigned char>& tree, std::size_t& cursor, std::string& value) {
    value.clear();
    while (cursor < tree.size() && tree[cursor]) {
        if (value.size() >= 4096) return false;
        value.push_back(static_cast<char>(tree[cursor++]));
    }
    if (cursor >= tree.size()) return false;
    ++cursor;
    return true;
}
}

bool parse_campaign_info(const std::string& text, const std::string& mission, CampaignInfo& info) {
    if (text.empty() || text.size() > 1024 * 1024) return false;
    std::vector<Node> nodes;
    if (!Parser(text).header(nodes)) return false;
    const auto* name = find(nodes, "name");
    const auto* title = find(nodes, "displaytitle");
    if (!name || name->value.empty() || name->value.size() > 255) return false;
    CampaignInfo result;
    result.mission_file = normalize_mission(mission);
    result.id = name->value;
    result.title = title && !title->value.empty() && title->value.front() != '#' ? title->value : name->value;
    if (const auto* version = find(nodes, "version")) result.version = version->value;
    if (const auto* author = find(nodes, "author")) result.author = author->value;
    // Identity survives malformed mode blocks. Only numbered chapters with a map
    // are offered; arbitrary nested metadata is never interpreted as a chapter.
    std::vector<Node> tree;
    Parser(text).parse(tree);
    if (const auto* root = find(tree, "mission")) if (const auto* modes = find(root->children, "modes")) {
        for (const auto& mode : modes->children) {
            auto& chapters = result.chapters[lower(mode.key)];
            for (const auto& node : mode.children) {
                int number = 0;
                const auto parsed = std::from_chars(node.key.data(), node.key.data() + node.key.size(), number);
                const auto* map = find(node.children, "map");
                if (parsed.ec != std::errc{} || parsed.ptr != node.key.data() + node.key.size() || number < 1 || number > 250 ||
                    !map || map->value.empty() || map->value.size() > 255) continue;
                const auto* display = find(node.children, "displayname");
                chapters.push_back({number, map->value, display && !display->value.empty() && display->value.front() != '#' ? display->value : map->value});
            }
            std::stable_sort(chapters.begin(), chapters.end(), [](const CampaignChapter& a, const CampaignChapter& b) { return a.number < b.number; });
            chapters.erase(std::unique(chapters.begin(), chapters.end(), [](const CampaignChapter& a, const CampaignChapter& b) { return a.number == b.number; }), chapters.end());
        }
    }
    info = std::move(result);
    return true;
}

const std::vector<CampaignChapter>* campaign_chapters(const CampaignInfo& info, const std::string& mode) {
    // Realism uses the campaign (coop) chapter list in shipped mission files.
    auto found = info.chapters.find(lower(mode));
    if (found == info.chapters.end() && lower(mode) == "realism") found = info.chapters.find("coop");
    return found == info.chapters.end() ? nullptr : &found->second;
}

bool read_vpk_campaigns(std::istream& file, std::map<std::string, CampaignInfo>& campaigns, const VpkArchiveReader& external) {
    unsigned char header[28]{};
    if (!file.read(reinterpret_cast<char*>(header), 12)) return false;
    const auto version = u32(header + 4), size = u32(header + 8);
    if (u32(header) != 0x55aa1234 || (version != 1 && version != 2) || !size || size > 32 * 1024 * 1024) return false;
    if (version == 2 && !file.read(reinterpret_cast<char*>(header + 12), 16)) return false;
    const std::uint64_t data_start = (version == 1 ? 12 : 28) + static_cast<std::uint64_t>(size);
    std::vector<unsigned char> tree(size);
    if (!file.read(reinterpret_cast<char*>(tree.data()), size)) return false;
    std::size_t cursor = 0;
    std::string extension, directory, filename;
    while (true) {
        if (!string(tree, cursor, extension)) return false;
        if (extension.empty()) return true;
        while (true) {
            if (!string(tree, cursor, directory)) return false;
            if (directory.empty()) break;
            while (true) {
                if (!string(tree, cursor, filename)) return false;
                if (filename.empty()) break;
                if (cursor + 18 > tree.size()) return false;
                const auto* entry = tree.data() + cursor;
                const auto preload = u16(entry + 4), archive = u16(entry + 6);
                const auto offset = u32(entry + 8), length = u32(entry + 12);
                if (u16(entry + 16) != 0xffff) return false;
                cursor += 18;
                if (preload > tree.size() - cursor) return false;
                const auto path = normalize_mission(directory + "/" + filename + "." + extension);
                if (lower(extension) == "txt" && path.rfind("missions/", 0) == 0 && length <= 1024 * 1024 &&
                    static_cast<std::uint64_t>(preload) + length <= 1024 * 1024 && (length == 0 || archive == 0x7fff || external)) {
                    std::string content(reinterpret_cast<const char*>(tree.data() + cursor), preload);
                    std::filesystem::path source;
                    if (length && archive != 0x7fff) {
                        std::string payload;
                        if (!external(archive, offset, length, payload, source) || payload.size() != length) { cursor += preload; continue; }
                        content += payload;
                    } else if (length) {
                        const auto previous_size = content.size();
                        content.resize(previous_size + length);
                        file.clear();
                        file.seekg(static_cast<std::streamoff>(data_start + offset));
                        if (!file.read(content.data() + previous_size, length)) return false;
                    }
                    CampaignInfo info;
                    if (parse_campaign_info(content, path, info)) { info.source_file = std::move(source); campaigns[path] = std::move(info); }
                }
                cursor += preload;
            }
        }
    }
}
}
