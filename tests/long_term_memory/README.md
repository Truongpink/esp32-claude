# LongTermMemory host tests

These tests compile the same `LongTermMemoryStore` implementation used by firmware.
They inject an in-memory filesystem, so they never mount, format, erase, or write the
ESP32 `memory` partition.

## Requirements

- CMake 3.16+
- A C++17 compiler
- pkg-config
- cJSON development package (for Debian/Ubuntu: `libcjson-dev`)

## Run

From this directory:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

The test filesystem simulates failed writes and failed atomic replacement while
retaining the previous committed document. It also simulates a new Store instance
to check persistence across a reboot boundary.

These are host unit tests of the shared storage/JSON/CRUD logic. They do not prove
LittleFS hardware behavior, ESP-IDF integration, power-loss characteristics of
the LittleFS implementation, or physical-device persistence.
