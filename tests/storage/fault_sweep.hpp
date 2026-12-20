#pragma once

#include <sqlite3.h>
#include <iterator>
#include <span>
#include <vector>

namespace fault_vfs {
// Test metadata only. A sync has no byte offset and records flags instead of size.
struct Event {
    int file;
    int size_or_flags;
    sqlite3_int64 offset;
    bool operator==(const Event&) const = default;
};

// Recognize one complete rollback-journal transaction. Anything else (including
// extra writes, different page sizes or sync flags) needs the full sweep.
constexpr int journal_records(std::span<const Event> trace) {
    constexpr int journal = SQLITE_OPEN_MAIN_JOURNAL, db = SQLITE_OPEN_MAIN_DB;
    constexpr int page = 4096, header = 512;
    if (trace.size() < 5 || (trace.size() - 5) % 4 != 0) return 0;
    const int records = static_cast<int>((trace.size() - 5) / 4);
    std::size_t i = 0;
    if (trace[i++] != Event{journal,header,0}) return 0;
    for (int r = 0; r < records; ++r) {
        const sqlite3_int64 offset = header + r * (page + 8);
        if (trace[i++] != Event{journal,4,offset} ||
            trace[i++] != Event{journal,page,offset + 4} ||
            trace[i++] != Event{journal,4,offset + 4 + page}) return 0;
    }
    if (trace[i++] != Event{journal,SQLITE_SYNC_FULL,-1} ||
        trace[i++] != Event{journal,12,0} ||
        trace[i++] != Event{journal,SQLITE_SYNC_FULL | SQLITE_SYNC_DATAONLY,-1}) return 0;
    for (int r = 0; r < records; ++r) {
        const auto& write = trace[i++];
        if (write.file != db || write.size_or_flags != page ||
            write.offset < 0 || write.offset % page != 0) return 0;
    }
    return trace[i] == Event{db,SQLITE_SYNC_FULL,-1} ? records : 0;
}

inline std::vector<int> select_positions(int count, std::span<const Event> trace, bool exhaustive) {
    const int records = !exhaustive && std::ssize(trace) == count ? journal_records(trace) : 0;
    std::vector<int> selected;
    for (int n = 1; n <= count; ++n) {
        // One-based ordinals preserve the alternating disk-full / I/O errors.
        // Keep all three writes in each of the first, middle and last pairs.
        if (records > 6 && n >= 2 && n <= 1 + 3 * records) {
            const int r = (n - 2) / 3;
            if (r >= 2 && r < records - 2 && r != records / 2 - 1 && r != records / 2)
                continue;
        }
        selected.push_back(n);
    }
    return selected;
}
} // namespace fault_vfs
