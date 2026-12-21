#pragma once
#include <ispentit/import_store.hpp>
#include <filesystem>
#include <optional>
#include <stdexcept>

namespace test_session {
// The setup routine must have released its connection. Preserve the scenario's
// original session marker, including deliberately uncertified recovery cases.
// Both the successful trace and every injection start from a fresh copy.
inline void copy_fixture(const std::filesystem::path& seed,const std::filesystem::path& trial) {
    for(const auto* suffix:{"-journal","-wal","-shm"}) {
        auto sidecar=seed;
        sidecar+=suffix;
        if(std::filesystem::exists(sidecar))throw std::runtime_error("Fault fixture still has a database sidecar");
    }
    std::filesystem::copy_file(seed,trial);
}

// Explicit successful close/reopen for fixtures testing cross-session removal.
// Moving the connection into an optional releases its lock before reopening.
inline void close_reopen(ispentit::storage::ImportStore& store,
                         const std::filesystem::path& path,std::string_view password) {
    const auto account=store.account().identity;
    std::optional<ispentit::storage::ImportStore> connection{std::move(store)};
    connection->certify({});
    connection.reset();
    store=ispentit::storage::ImportStore::open(path,password);
    store.select_account(account);
}
}
