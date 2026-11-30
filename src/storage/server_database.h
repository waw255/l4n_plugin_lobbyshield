#pragma once
#include <filesystem>
#include <string>

namespace lobbyscreening {
// Called only by the storage worker (or explicit save barrier). The immutable
// Snapshot preserves raw server-name bytes and complete per-server payloads.
bool write_server_database(const std::filesystem::path& path, const std::string& snapshot, std::string& error);
bool read_server_database(const std::filesystem::path& path, std::string& snapshot, std::size_t limit, std::string& error);
bool is_server_database(const std::filesystem::path& path);
std::filesystem::path server_database_path(const std::filesystem::path& directory);
}
