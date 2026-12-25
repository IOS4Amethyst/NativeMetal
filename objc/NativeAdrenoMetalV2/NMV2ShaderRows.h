// One line of text as rows of the kernel's shader list (native_adreno_shader_rows: 160 bytes with the end). Rows of several programs mix there, so
// the end of a cut row and the start of its continuation carry the same two digits.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace nm_v2_shader_rows {
constexpr size_t kRow = 158;

inline std::vector<std::string> split(const std::string &line) {
    uint32_t h = 2166136261u;
    for (unsigned char c : line) h = (h ^ c) * 16777619u;
    std::vector<std::string> rows;
    size_t at = 0;
    while (at < line.size()) {
        char tag[4];
        snprintf(tag, sizeof(tag), "%02x", (unsigned)((h + rows.size()) & 0xffu));
        std::string row;
        if (!rows.empty()) {
            char before[4];
            snprintf(before, sizeof(before), "%02x", (unsigned)((h + rows.size() - 1u) & 0xffu));
            row = std::string("+") + before + "|";
        }
        const size_t room = kRow - row.size();
        if (line.size() - at <= room) {
            row += line.substr(at);
            at = line.size();
        } else {
            row += line.substr(at, room - 3u) + "~" + tag;
            at += room - 3u;
        }
        rows.push_back(row);
    }
    return rows;
}
} // namespace nm_v2_shader_rows
