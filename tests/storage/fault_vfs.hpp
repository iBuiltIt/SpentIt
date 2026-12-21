#pragma once
#include "fault_sweep.hpp"
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <unistd.h>

// Test-only VFS proxy: all I/O reaches the original VFS except one selected
// write/sync failure or abrupt process exit. Never linked into production code.
namespace fault_vfs {
inline sqlite3_vfs* base = nullptr;
inline sqlite3_vfs wrapper{};
inline int remaining = -1, seen = 0, code = 0;
inline bool syncs = true, fired = false, crash = false;
// Never allocate in a VFS callback. Overlong traces run exhaustively.
inline std::array<Event, 4096> trace;
inline int trace_count = 0;
inline bool recording = false;
struct alignas(std::max_align_t) File { sqlite3_file header; sqlite3_file* real; int kind; };
inline File* file(sqlite3_file* f) { return reinterpret_cast<File*>(f); }
inline bool trip(Event event) {
    if (event.offset == -1 && !syncs) return false;
    if (recording && seen < std::ssize(trace)) trace[static_cast<std::size_t>(seen)] = event;
    ++seen;
    if (remaining > 0 && --remaining == 0) {
        fired = true;
        if (crash) _exit(71);
        return true;
    }
    return false;
}
inline int close(sqlite3_file* f) { return file(f)->real->pMethods->xClose(file(f)->real); }
inline int read(sqlite3_file* f, void* p, int n, sqlite3_int64 off) { return file(f)->real->pMethods->xRead(file(f)->real,p,n,off); }
inline int write(sqlite3_file* f, const void* p, int n, sqlite3_int64 off) {
    if (trip({file(f)->kind,n,off})) return code;
    return file(f)->real->pMethods->xWrite(file(f)->real,p,n,off);
}
inline int truncate(sqlite3_file* f, sqlite3_int64 n) { return file(f)->real->pMethods->xTruncate(file(f)->real,n); }
inline int sync(sqlite3_file* f, int flags) {
    if (trip({file(f)->kind,flags,-1})) return SQLITE_IOERR_FSYNC;
    return file(f)->real->pMethods->xSync(file(f)->real,flags);
}
inline int size(sqlite3_file* f, sqlite3_int64* n) { return file(f)->real->pMethods->xFileSize(file(f)->real,n); }
inline int lock(sqlite3_file* f,int n) { return file(f)->real->pMethods->xLock(file(f)->real,n); }
inline int unlock(sqlite3_file* f,int n) { return file(f)->real->pMethods->xUnlock(file(f)->real,n); }
inline int reserved(sqlite3_file* f,int* n) { return file(f)->real->pMethods->xCheckReservedLock(file(f)->real,n); }
inline int control(sqlite3_file* f,int n,void* p) { return file(f)->real->pMethods->xFileControl(file(f)->real,n,p); }
inline int sector(sqlite3_file* f) { return file(f)->real->pMethods->xSectorSize(file(f)->real); }
inline int device(sqlite3_file* f) { return file(f)->real->pMethods->xDeviceCharacteristics(file(f)->real); }
inline int map(sqlite3_file* f,int i,int n,int extend,void volatile** p) { return file(f)->real->pMethods->xShmMap(file(f)->real,i,n,extend,p); }
inline int shm_lock(sqlite3_file* f,int off,int n,int flags) { return file(f)->real->pMethods->xShmLock(file(f)->real,off,n,flags); }
inline void barrier(sqlite3_file* f) { file(f)->real->pMethods->xShmBarrier(file(f)->real); }
inline int unmap(sqlite3_file* f,int n) { return file(f)->real->pMethods->xShmUnmap(file(f)->real,n); }
inline int fetch(sqlite3_file* f,sqlite3_int64 off,int n,void** p) { return file(f)->real->pMethods->xFetch(file(f)->real,off,n,p); }
inline int unfetch(sqlite3_file* f,sqlite3_int64 off,void* p) { return file(f)->real->pMethods->xUnfetch(file(f)->real,off,p); }
inline const sqlite3_io_methods methods = {3,close,read,write,truncate,sync,size,lock,unlock,reserved,control,sector,device,map,shm_lock,barrier,unmap,fetch,unfetch};
inline int open(sqlite3_vfs*,const char* name,sqlite3_file* f,int flags,int* out) {
    auto* proxy = file(f);
    proxy->kind = flags & (SQLITE_OPEN_MAIN_DB | SQLITE_OPEN_MAIN_JOURNAL);
    proxy->real = reinterpret_cast<sqlite3_file*>(reinterpret_cast<char*>(f) + sizeof(File));
    int rc = base->xOpen(base,name,proxy->real,flags,out);
    if (rc == SQLITE_OK) proxy->header.pMethods = &methods;
    return rc;
}
inline void install() {
    base = sqlite3_vfs_find(nullptr);
    wrapper = *base;
    wrapper.zName = "ispentit-test-faults";
    wrapper.szOsFile = static_cast<int>(sizeof(File)) + base->szOsFile;
    wrapper.xOpen = open;
    if (sqlite3_vfs_register(&wrapper,1) != SQLITE_OK) std::abort();
}
inline void arm(int nth, int error = SQLITE_IOERR_WRITE, bool include_sync = true, bool abrupt = false) {
    recording = nth == -1 && include_sync;
    if (nth == -1) trace_count = 0;
    remaining=nth; code=error; syncs=include_sync; crash=abrupt; seen=0; fired=false;
}
inline void disarm() {
    if (recording) trace_count = seen;
    recording=false; remaining=-1; crash=false;
}

inline std::vector<int> sweep_positions(int count) {
    const char* mode = std::getenv("ISPENTIT_EXHAUSTIVE");
    std::span<const Event> events;
    if (trace_count <= std::ssize(trace)) events = std::span(trace).first(static_cast<std::size_t>(trace_count));
    auto selected = select_positions(count, events, mode && std::string_view(mode) == "1");
    std::fprintf(stderr, "Sweep %zu/%d\n", selected.size(), count);
    return selected;
}

// Run the successful control first to measure the operation. Each trial still
// owns its fixture, fault arming, recovery and retry checks.
template<class Trial>
int sweep(int limit, Trial trial) {
    trace_count = 0;
    if (trial(-1) || trace_count <= 0 || trace_count >= limit - 1)
        throw std::runtime_error("Invalid fault sweep control");
    const int count = trace_count;
    for (int n : sweep_positions(count))
        if (!trial(n)) throw std::runtime_error("I/O fault position was not reached");
    return count;
}

template<class Trial>
void sweep_both(int limit, Trial trial) {
    const int count = sweep(limit, [&](int n) { return trial(false, n); });
    for (int n : sweep_positions(count))
        if (!trial(true, n)) throw std::runtime_error("Crash position was not reached");
    // The forked control must still complete without an extra write or sync.
    if (trial(true, count + 1)) throw std::runtime_error("Unexpected extra crash position");
}
} // namespace fault_vfs
