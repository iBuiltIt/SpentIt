#include "../../src/storage/document_lock.hpp"
#include <cstdlib>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include <random>
#else
#include <unistd.h>
#endif

namespace ispentit::storage {
namespace {
namespace fs = std::filesystem;

fs::path make_root() {
    const auto temp = fs::canonical(fs::temp_directory_path());
#ifdef _WIN32
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto root = temp / ("ispentit-test-locks-" + std::to_string(random()));
        if (fs::create_directory(root)) return root;
    }
#else
    auto name = (temp / "ispentit-test-locks-XXXXXX").string();
    if (::mkdtemp(name.data())) return name;
#endif
    throw std::runtime_error("Cannot create temporary test lock directory");
}

// Initialize before main so even a fork before the first open shares the root.
// The normal lock code creates and validates the private Locks subdirectory.
struct TestLocks {
    const fs::path root = make_root();
#ifndef _WIN32
    const pid_t owner = ::getpid();
#endif
    ~TestLocks() {
#ifndef _WIN32
        if (::getpid() != owner) return;
#endif
        std::error_code error;
        fs::remove_all(root, error);
    }
};
const TestLocks locks;
}

fs::path DocumentLock::default_directory() {
    return locks.root / "Locks";
}
}
