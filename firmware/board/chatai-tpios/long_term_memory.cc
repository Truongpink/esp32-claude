#include "long_term_memory.h"
#include "long_term_memory_store.h"

#include <esp_log.h>
#include <esp_littlefs.h>
#include <esp_partition.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>

namespace {
constexpr char TAG[] = "LongTermMemory";
constexpr char kPartitionLabel[] = "memory";
constexpr char kMountPoint[] = "/memory";
constexpr char kDataPath[] = "/memory/records.json";
constexpr char kTempPath[] = "/memory/records.tmp";
constexpr uint32_t kExpectedOffset = 0x720000;
constexpr uint32_t kExpectedSize = 0x0E0000;
constexpr size_t kProbeBytes = 512;

std::mutex g_mutex;
bool g_init_attempted = false;
bool g_ready = false;
esp_err_t g_init_result = ESP_ERR_INVALID_STATE;
esp_err_t g_last_error = ESP_ERR_INVALID_STATE;

esp_err_t CheckPartitionBlank(const esp_partition_t* partition, bool& is_blank) {
    if (partition == nullptr) return ESP_ERR_INVALID_ARG;

    std::array<uint8_t, kProbeBytes> buffer{};
    is_blank = true;

    for (size_t offset = 0; offset < partition->size; offset += buffer.size()) {
        const size_t length = std::min<size_t>(buffer.size(), static_cast<size_t>(partition->size) - offset);
        const esp_err_t result = esp_partition_read(partition, offset, buffer.data(), length);
        if (result != ESP_OK) return result;

        if (!std::all_of(buffer.begin(), buffer.begin() + length,
                         [](uint8_t value) { return value == 0xFF; })) {
            is_blank = false;
            return ESP_OK;
        }
    }
    return ESP_OK;
}

esp_err_t MountLittleFS() {
    esp_vfs_littlefs_conf_t config{};
    config.base_path = kMountPoint;
    config.partition_label = kPartitionLabel;
    config.format_if_mount_failed = false;
    config.dont_mount = false;
    config.grow_on_mount = false;
    return esp_vfs_littlefs_register(&config);
}

class LittleFsFileSystem final : public chatai::memory::FileSystem {
public:
    esp_err_t ReadDocument(std::string& document) override {
        FILE* file = std::fopen(kDataPath, "rb");
        if (file == nullptr) return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;

        if (std::fseek(file, 0, SEEK_END) != 0) {
            std::fclose(file);
            return ESP_FAIL;
        }
        const long file_size = std::ftell(file);
        if (file_size <= 0 || static_cast<size_t>(file_size) > 64 * 1024) {
            std::fclose(file);
            return ESP_ERR_INVALID_SIZE;
        }
        if (std::fseek(file, 0, SEEK_SET) != 0) {
            std::fclose(file);
            return ESP_FAIL;
        }

        std::string loaded(static_cast<size_t>(file_size), '\0');
        const size_t bytes_read = std::fread(loaded.data(), 1, loaded.size(), file);
        const int close_result = std::fclose(file);
        if (bytes_read != loaded.size() || close_result != 0) return ESP_FAIL;
        document = std::move(loaded);
        return ESP_OK;
    }

    esp_err_t WriteDocumentAtomically(const std::string& document) override {
        FILE* file = std::fopen(kTempPath, "wb");
        if (file == nullptr) return ESP_FAIL;

        const size_t written = std::fwrite(document.data(), 1, document.size(), file);
        const int flush_result = std::fflush(file);
        const int close_result = std::fclose(file);
        if (written != document.size() || flush_result != 0 || close_result != 0) {
            std::remove(kTempPath);
            return ESP_FAIL;
        }
        if (std::rename(kTempPath, kDataPath) != 0) {
            std::remove(kTempPath);
            return ESP_FAIL;
        }
        return ESP_OK;
    }
};

LittleFsFileSystem g_file_system;
chatai::memory::Store g_store(g_file_system);
}  // namespace

esp_err_t LongTermMemory::Initialize() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_init_attempted) return g_init_result;
    g_init_attempted = true;

    const esp_partition_t* partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, kPartitionLabel);
    if (partition == nullptr) {
        ESP_LOGE(TAG, "Partition '%s' not found; storage remains disabled", kPartitionLabel);
        g_init_result = ESP_ERR_NOT_FOUND;
        g_last_error = g_init_result;
        return g_init_result;
    }
    if (partition->address != kExpectedOffset || partition->size != kExpectedSize) {
        ESP_LOGE(TAG, "Partition geometry mismatch: offset=0x%08lx size=0x%08lx",
                 static_cast<unsigned long>(partition->address),
                 static_cast<unsigned long>(partition->size));
        g_init_result = ESP_ERR_INVALID_STATE;
        g_last_error = g_init_result;
        return g_init_result;
    }

    esp_err_t result = MountLittleFS();
    if (result != ESP_OK) {
        bool is_blank = false;
        const esp_err_t probe_result = CheckPartitionBlank(partition, is_blank);
        if (probe_result != ESP_OK) {
            ESP_LOGE(TAG, "Mount failed (%s); blank-partition check failed (%s); no format attempted",
                     esp_err_to_name(result), esp_err_to_name(probe_result));
            g_init_result = probe_result;
            g_last_error = g_init_result;
            return g_init_result;
        }
        if (!is_blank) {
            ESP_LOGE(TAG, "Mount failed (%s) on non-empty partition; refusing to format or erase memory",
                     esp_err_to_name(result));
            g_init_result = result;
            g_last_error = g_init_result;
            return g_init_result;
        }

        ESP_LOGW(TAG, "Partition is fully erased; formatting it once for first-time LittleFS initialization");
        result = esp_littlefs_format(kPartitionLabel);
        if (result == ESP_OK) result = MountLittleFS();
    }

    g_init_result = result;
    g_last_error = result;
    g_ready = result == ESP_OK;
    if (g_ready) {
        size_t total_bytes = 0;
        size_t used_bytes = 0;
        if (esp_littlefs_info(kPartitionLabel, &total_bytes, &used_bytes) == ESP_OK) {
            ESP_LOGI(TAG, "LittleFS ready: total=%u used=%u free=%u",
                     static_cast<unsigned>(total_bytes),
                     static_cast<unsigned>(used_bytes),
                     static_cast<unsigned>(total_bytes - used_bytes));
        } else {
            ESP_LOGI(TAG, "LittleFS mounted on partition '%s'", kPartitionLabel);
        }
    } else {
        ESP_LOGE(TAG, "LittleFS initialization failed: %s; no existing data was formatted",
                 esp_err_to_name(result));
    }
    return result;
}

bool LongTermMemory::IsReady() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_ready;
}

void LongTermMemory::GetStatus(LongTermMemoryStatus& status) {
    std::lock_guard<std::mutex> lock(g_mutex);
    status = LongTermMemoryStatus{};

    const esp_partition_t* partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, kPartitionLabel);
    status.partition_found = partition != nullptr;
    if (partition != nullptr) {
        status.address = partition->address;
        status.size = partition->size;
        if (partition->address != kExpectedOffset || partition->size != kExpectedSize) {
            status.last_error = ESP_ERR_INVALID_STATE;
            return;
        }
    } else {
        status.last_error = ESP_ERR_NOT_FOUND;
        return;
    }

    status.filesystem_mounted = g_ready;
    status.last_error = g_last_error;
    if (g_ready) {
        const esp_err_t stats_result = esp_littlefs_info(
            kPartitionLabel, &status.total_bytes, &status.used_bytes);
        status.stats_available = stats_result == ESP_OK;
        if (stats_result != ESP_OK) {
            status.last_error = stats_result;
        }
    }
}

esp_err_t LongTermMemory::Upsert(const LongTermMemoryRecord& record) {
    if (!chatai::memory::Store::IsValidRecord(record)) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready) {
        g_last_error = ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t result = g_store.Upsert(record);
    g_last_error = result;
    return result;
}

esp_err_t LongTermMemory::ReadAll(std::vector<LongTermMemoryRecord>& records) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready) return ESP_ERR_INVALID_STATE;

    const esp_err_t result = g_store.ReadAll(records);
    g_last_error = result;
    return result;
}

esp_err_t LongTermMemory::Remove(const std::string& key) {
    if (!chatai::memory::Store::IsValidKey(key)) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready) {
        g_last_error = ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t result = g_store.Remove(key);
    g_last_error = result;
    return result;
}

esp_err_t LongTermMemory::GetStats(size_t& total_bytes, size_t& used_bytes) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready) {
        g_last_error = ESP_ERR_INVALID_STATE;
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t result = esp_littlefs_info(kPartitionLabel, &total_bytes, &used_bytes);
    g_last_error = result;
    return result;
}
