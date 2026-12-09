#pragma once

#include <esp_err.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct LongTermMemoryRecord {
    std::string key;
    std::string kind;   // "fact", "preference", or "summary"
    std::string value;
};

struct LongTermMemoryStatus {
    bool partition_found = false;
    uint32_t address = 0;
    uint32_t size = 0;
    bool filesystem_mounted = false;
    bool stats_available = false;
    size_t total_bytes = 0;
    size_t used_bytes = 0;
    esp_err_t last_error = ESP_ERR_INVALID_STATE;
};

class LongTermMemory {
public:
    // Mounts the dedicated "memory" LittleFS partition. Safe to call once at boot.
    static esp_err_t Initialize();
    static bool IsReady();
    static void GetStatus(LongTermMemoryStatus& status);

    // Upserts one curated fact, preference, or summary. Keys are unique.
    static esp_err_t Upsert(const LongTermMemoryRecord& record);
    static esp_err_t ReadAll(std::vector<LongTermMemoryRecord>& records);
    static esp_err_t Remove(const std::string& key);
    static esp_err_t GetStats(size_t& total_bytes, size_t& used_bytes);
    static void RunDiagnostics();
};
