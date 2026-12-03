#pragma once

#include <esp_err.h>
#include <cstddef>
#include <string>

class PromptStore {
public:
    static constexpr size_t kMaxPromptBytes = 10000;

    // Reads the Flash profile. found=false means no valid Flash copy exists;
    // callers may then fall back to the legacy NVS profile.
    static esp_err_t Read(const char* profile, std::string& value, bool& found);

    // Saves a profile transactionally. previous_value is the last known-good
    // value from Flash or legacy NVS and is used as the recovery copy when the
    // profile has not yet been migrated to Flash.
    static esp_err_t Save(const char* profile,
                          const std::string& value,
                          const std::string& previous_value,
                          bool previous_exists);
};
