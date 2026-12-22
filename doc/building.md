# Building

Last updated: 2026-11-19

The release rules database is version 2 and upgrades version-1 files on open.
The rules-off build still writes version 69. The application version is 1.0.8.
See [release schema](release-schema.md) for upgrade behavior.

## Prerequisites

- CMake 3.21 or newer, Ninja, and a C++20 compiler.
- The application also needs Qt 6, OpenSSL, the pinned SQLCipher amalgamation,
  and PCRE2 10.49. Engine-only builds need none of those.
- Sanitizers need Clang or GCC on a non-Windows platform.

Platform setup is in [linux-development-setup.md](linux-development-setup.md)
and [windows-development-setup.md](windows-development-setup.md). Qt and
SQLCipher provenance are in `third_party/qt/README.md` and
`third_party/sqlcipher/README.md`.

## Engine

From the repository root:

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

The same pattern works for the `release` and `sanitized` presets. Each preset
uses an ignored `build/<preset>/` tree. In-source configuration is rejected.
`BUILD_TESTING=OFF` disables tests. Release tests still run; they do not depend
on `NDEBUG`.

Optional rules-only engine tests, without the application:

```sh
cmake -S . -B build/rules-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DISPENTIT_RULES=ON
cmake --build build/rules-debug
ctest --test-dir build/rules-debug --output-on-failure
```

## SQLCipher amalgamation

Ordinary engine builds do not download it. Prepare the pinned source before an
application build:

```sh
curl --fail --location https://github.com/sqlcipher/sqlcipher/archive/refs/tags/v4.19.0.tar.gz -o /tmp/ispentit-sqlcipher-4.19.0.tar.gz
python3 tools/prepare_sqlcipher.py /tmp/ispentit-sqlcipher-4.19.0.tar.gz
```

Point `OPENSSL_ROOT_DIR` at the installed OpenSSL if CMake cannot find it. On
this macOS setup that path is `/opt/homebrew/opt/openssl@3`.

## Application

```sh
cmake -S . -B build/import-ui-rules-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/opt/homebrew \
  -DOPENSSL_ROOT_DIR=/opt/homebrew/opt/openssl@3 \
  -DISPENTIT_STORAGE_PROTOTYPE=ON -DISPENTIT_IMPORT_WORKFLOW=ON \
  -DISPENTIT_IMPORT_UI=ON -DISPENTIT_RULES=ON \
  -DISPENTIT_SQLCIPHER_SOURCE="$PWD/build/dependencies/sqlcipher-build" \
  -DISPENTIT_APPLICATION_OUTPUT_DIRECTORY="$PWD/build"
cmake --build build/import-ui-rules-release --target ispentit_import_experiment -j 2
./build/iSpentIt
```

`CMAKE_PREFIX_PATH` and `OPENSSL_ROOT_DIR` are local examples, not hardcoded
requirements. A rules-off tree uses the same flags with `ISPENTIT_RULES=OFF`.
Import-workflow builds need PCRE2 even when rules are off.

The flags `ISPENTIT_STORAGE_PROTOTYPE` and `ISPENTIT_IMPORT_WORKFLOW` enable the
application storage and import targets. They are not a separate prototype to
run instead of `./build/iSpentIt`.

Run the tests that cover the change. A configure command is not a passing run.
Record the host, the build, and the result in the work notes you give the
owner. Do not treat an old status page as a current green run.

For a reproducible Release test build, configure with `cmake --preset app-release`
and build with `cmake --build --preset app-release`. Pass the local Qt and
OpenSSL search paths as needed. The CTest preset defaults to four jobs.
Use six for the durability group on this eight-core Mac.

```sh
ctest --preset app-release -L '^core$'
ctest --preset app-release -L '^durability$' -j 6
ctest --preset app-release -L '^native$'
python3 tools/run_release_tests.py --output build/release-test-run
```

Run the core tests during development and the affected fault tests for storage
changes. Run the complete suite regularly and before release. The complete
run includes the native dark Help tests on macOS. Unlock the desktop before
running that group. When the desktop is unavailable, run with `--exclude-native`
and follow up with a separate run using `--label native` on the unlocked Mac.
An output directory for the runner must be new. By default it runs core and
native tests with four workers, then durability tests with six. Use `--jobs N`
to run the entire selection with one worker limit. The manifest records the
planned registrations, actual results, elapsed time and worker counts by phase.
The two-phase run keeps separate logs and JUnit files under `other/` and
`durability/` as well as combined results at the top level. A failing phase
does not prevent the next phase from running. Missing or skipped registrations
make a run incomplete. Use `--verbose` to stream the progress from fault sweeps.
Run `python3 tests/tools/release_runner.py` to check the runner itself.

The import, mapped account, transfer, and Review sweeps expose one CTest per
operation and fault mode. To reproduce a failure, use the full test name
(for example, `ctest --preset app-release -R '^transferstore\.crashes\.4$' -V`).
These tests enumerate writes and syncs on a successful operation trace and
inject one error or process exit at a time. For a single recognized rollback
journal with more than six page records, the default sweep keeps all three
writes in each of the first two, middle two and last two records. It preserves
the original position numbers, every header write, every sync and every
main database write. Short, mixed, unrecognized and oversized traces run in
full. Each `Sweep selected/total` line reports how many positions are used.

Use `python3 tools/run_release_tests.py --exhaustive --output build/release-full-sweeps`
to cover every position in those sweeps. The manifest records the mode.
For direct CTest runs, set `ISPENTIT_EXHAUSTIVE=1` in the environment.
Both modes keep the separate commit boundary checks and the existing bounded
scenarios, including password changes.

For repeated fault trials, prepare a synthetic starting file once per scenario.
Release all store connections and check for database sidecars before copying
it into a fresh trial directory. Preserve the scenario's intended session state.
Certifying a recovery fixture would expire the Undo history under test. Run the
successful trace on a separate copy too, and keep the original seed untouched.
Each trial still uses normal encryption, disk synchronization and recovery.
