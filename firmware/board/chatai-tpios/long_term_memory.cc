#include "long_term_memory.h"
#include "long_term_memory_store.h"

#include <esp_log.h>
#include <esp_littlefs.h>
#include <esp_partition.h>
#include <esp_timer.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <mutex>
#include <utility>

namespace {
constexpr char TAG[] = "LongTermMemory";
constexpr char kPartitionLabel[] = "memory";
constexpr char kMountPoint[] = "/memory";
constexpr char kDataPath[] = "/memory/records.json";
constexpr char kTempPath[] = "/memory/records.tmp";
constexpr char kDiagCrudPath[] = "/memory/.diag_crud.json";
constexpr char kDiagCrudTempPath[] = "/memory/.diag_crud.tmp";
constexpr char kDiagPersistPath[] = "/memory/.diag_persist.json";
constexpr char kDiagPersistTempPath[] = "/memory/.diag_persist.tmp";
constexpr char kDiagPendingPath[] = "/memory/.diag_reboot_pending";
constexpr char kDiagPendingTempPath[] = "/memory/.diag_reboot_pending.tmp";
constexpr char kDiagDonePath[] = "/memory/.diag_reboot_done";
constexpr char kDiagDoneTempPath[] = "/memory/.diag_reboot_done.tmp";
constexpr uint32_t kExpectedOffset = 0x720000;
constexpr uint32_t kExpectedSize = 0x0E0000;
constexpr size_t kProbeBytes = 512;

std::mutex g_mutex;
bool g_init_attempted = false;
bool g_ready = false;
esp_err_t g_init_result = ESP_ERR_INVALID_STATE;
esp_err_t g_last_error = ESP_ERR_INVALID_STATE;
LongTermMemoryDiagnosticsStatus g_diagnostics;
LongTermMemoryRecallStatus g_recall_status;

std::string LowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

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
    LittleFsFileSystem(const char* data_path, const char* temp_path)
        : data_path_(data_path), temp_path_(temp_path) {}

    esp_err_t ReadDocument(std::string& document) override {
        FILE* file = std::fopen(data_path_, "rb");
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
        FILE* file = std::fopen(temp_path_, "wb");
        if (file == nullptr) return ESP_FAIL;

        const size_t written = std::fwrite(document.data(), 1, document.size(), file);
        const int flush_result = std::fflush(file);
        const int close_result = std::fclose(file);
        if (written != document.size() || flush_result != 0 || close_result != 0) {
            std::remove(temp_path_);
            return ESP_FAIL;
        }
        if (std::rename(temp_path_, data_path_) != 0) {
            std::remove(temp_path_);
            return ESP_FAIL;
        }
        return ESP_OK;
    }

private:
    const char* data_path_;
    const char* temp_path_;
};

class MemoryFileSystem final : public chatai::memory::FileSystem {
public:
    esp_err_t ReadDocument(std::string& output) override {
        if (read_error != ESP_OK) return read_error;
        if (!exists) return ESP_ERR_NOT_FOUND;
        output = document;
        return ESP_OK;
    }
    esp_err_t WriteDocumentAtomically(const std::string& input) override {
        if (fail_write) return ESP_FAIL;
        document = input;
        exists = true;
        return ESP_OK;
    }
    void Seed(const std::string& input) { document = input; exists = true; }

    std::string document;
    bool exists = false;
    bool fail_write = false;
    esp_err_t read_error = ESP_OK;
};

bool ReadMarker(const char* path, const char* expected) {
    FILE* file = std::fopen(path, "rb");
    if (file == nullptr) return false;
    char buffer[16]{};
    const size_t count = std::fread(buffer, 1, sizeof(buffer), file);
    const bool ok = std::fclose(file) == 0 &&
        count == std::strlen(expected) &&
        std::memcmp(buffer, expected, count) == 0;
    return ok;
}

bool WriteMarkerAtomically(const char* path, const char* temp_path, const char* value) {
    FILE* file = std::fopen(temp_path, "wb");
    if (file == nullptr) return false;
    const size_t length = std::strlen(value);
    const size_t written = std::fwrite(value, 1, length, file);
    const int flush_result = std::fflush(file);
    const int close_result = std::fclose(file);
    if (written != length || flush_result != 0 || close_result != 0) {
        std::remove(temp_path);
        return false;
    }
    if (std::rename(temp_path, path) != 0) {
        std::remove(temp_path);
        return false;
    }
    return true;
}

void AppendDiagnosticFailure(std::string& failures, const char* name) {
    constexpr size_t kMaxFailureText = 512;
    if (failures.size() >= kMaxFailureText) return;
    if (!failures.empty()) {
        if (failures.size() + 2 >= kMaxFailureText) return;
        failures += "; ";
    }
    const size_t remaining = kMaxFailureText - failures.size();
    failures.append(name, std::min(std::strlen(name), remaining));
}

bool RunRamDiagnostics(size_t& passed, size_t& total, std::string& failures) {
    bool all_ok = true;
    auto check = [&](bool ok, const char* name) {
        ++total;
        if (ok) {
            ++passed;
            ESP_LOGI(TAG, "RAM_TEST PASS: %s", name);
        } else {
            all_ok = false;
            ESP_LOGE(TAG, "RAM_TEST FAIL: %s", name);
            AppendDiagnosticFailure(failures, name);
        }
    };

    MemoryFileSystem fs;
    chatai::memory::Store store(fs);
    check(store.Upsert({"__chatai_diag_ram", "fact", "created"}) == ESP_OK,
          "create");
    std::vector<LongTermMemoryRecord> records;
    esp_err_t result = store.ReadAll(records);
    check(result == ESP_OK && records.size() == 1 && records[0].value == "created",
          "read");
    check(store.Upsert({"__chatai_diag_ram", "preference", "updated"}) == ESP_OK,
          "update existing key");
    records.clear();
    result = store.ReadAll(records);
    check(result == ESP_OK && records.size() == 1 &&
          records[0].kind == "preference" && records[0].value == "updated",
          "verify update");
    check(store.Remove("__chatai_diag_ram") == ESP_OK, "delete");

    check(store.Upsert({std::string(65, 'k'), "fact", "v"}) == ESP_ERR_INVALID_ARG,
          "reject oversized key");
    check(store.Upsert({"key", "fact", std::string(769, 'v')}) == ESP_ERR_INVALID_ARG,
          "reject oversized value");
    check(store.Upsert({"key", "unknown", "v"}) == ESP_ERR_INVALID_ARG,
          "reject unknown record kind");

    fs.Seed("{invalid-json");
    records.clear();
    check(store.ReadAll(records) == ESP_ERR_INVALID_RESPONSE, "reject malformed JSON");

    MemoryFileSystem limit_fs;
    chatai::memory::Store limit_store(limit_fs);
    std::string limit_document = "{\"schema\":1,\"records\":[";
    for (size_t i = 0; i < 64; ++i) {
        if (i != 0) limit_document += ",";
        limit_document += "{\"key\":\"__diag_" + std::to_string(i) +
            "\",\"kind\":\"fact\",\"value\":\"v\"}";
    }
    limit_document += "]}";
    limit_fs.Seed(limit_document);
    check(limit_store.Upsert({"__diag_overflow", "fact", "v"}) == ESP_ERR_NO_MEM,
          "enforce 64-record limit");

    MemoryFileSystem failure_fs;
    chatai::memory::Store failure_store(failure_fs);
    bool failure_ok = failure_store.Upsert({"__diag_stable", "fact", "old"}) == ESP_OK;
    const std::string committed = failure_fs.document;
    failure_fs.fail_write = true;
    failure_ok = failure_ok &&
        failure_store.Upsert({"__diag_stable", "fact", "new"}) == ESP_FAIL &&
        failure_fs.document == committed;
    check(failure_ok, "failed write preserves committed document");

    MemoryFileSystem read_fs;
    chatai::memory::Store read_store(read_fs);
    read_fs.Seed("{\"schema\":1,\"records\":[]}");
    read_fs.read_error = ESP_FAIL;
    records.clear();
    check(read_store.ReadAll(records) == ESP_FAIL, "propagate read failure");
    return all_ok;
}

LittleFsFileSystem g_file_system(kDataPath, kTempPath);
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

esp_err_t LongTermMemory::Search(const std::string& query,
                                 std::vector<LongTermMemoryRecord>& matches) {
    if (query.empty() || query.size() > 128) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready) return ESP_ERR_INVALID_STATE;
    std::vector<LongTermMemoryRecord> records;
    const esp_err_t result = g_store.ReadAll(records);
    if (result != ESP_OK) { g_last_error = result; return result; }

    const std::string normalized_query = LowerAscii(query);
    std::vector<std::string> terms;
    size_t start = 0;
    while (start < normalized_query.size()) {
        while (start < normalized_query.size() && normalized_query[start] == ' ') ++start;
        size_t end = normalized_query.find(' ', start);
        if (end == std::string::npos) end = normalized_query.size();
        if (end > start) {
            std::string term = normalized_query.substr(start, end - start);
            while (!term.empty() && std::ispunct(static_cast<unsigned char>(term.front()))) term.erase(term.begin());
            while (!term.empty() && std::ispunct(static_cast<unsigned char>(term.back()))) term.pop_back();
            if (!term.empty() && term != "ngay" && term != "ngày" && term != "thang" && term != "tháng" &&
                term != "su" && term != "sự" && term != "kien" && term != "kiện" &&
                term != "co" && term != "có" && term != "la" && term != "là" &&
                term != "cua" && term != "của" && term != "ve" && term != "về" &&
                term != "anh" && term != "gi" && term != "gì" && term != "nao" && term != "nào") {
                terms.push_back(std::move(term));
            }
        }
        start = end + 1;
    }

    matches.clear();
    for (const auto& record : records) {
        const std::string searchable = LowerAscii(record.key + " " + record.value);
        bool matched = searchable.find(normalized_query) != std::string::npos;
        if (!matched && !terms.empty()) {
            matched = std::all_of(terms.begin(), terms.end(), [&](const auto& term) {
                return searchable.find(term) != std::string::npos;
            });
        }
        if (matched) matches.push_back(record);
    }
    g_recall_status.attempted = true;
    g_recall_status.query = query.substr(0, 128);
    g_recall_status.match_count = matches.size();
    g_recall_status.uptime_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    g_last_error = ESP_OK;
    return ESP_OK;
}

void LongTermMemory::GetRecallStatus(LongTermMemoryRecallStatus& status) {
    std::lock_guard<std::mutex> lock(g_mutex);
    status = g_recall_status;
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

void LongTermMemory::RunDiagnostics() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_diagnostics = LongTermMemoryDiagnosticsStatus{};
    if (!g_ready) {
        g_diagnostics.completed = true;
        g_diagnostics.overall_status = "SKIPPED";
        g_diagnostics.failures = "LittleFS is not mounted";
        g_diagnostics.uptime_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
        ESP_LOGW(TAG, "DIAGNOSTICS SKIPPED: LittleFS is not mounted");
        return;
    }

    ESP_LOGI(TAG, "========== LongTermMemory diagnostics START ==========");
    std::string failures;
    size_t ram_passed = 0, ram_total = 0;
    const bool ram_ok = RunRamDiagnostics(ram_passed, ram_total, failures);
    g_diagnostics.ram_passed = ram_passed;
    g_diagnostics.ram_total = ram_total;
    ESP_LOGI(TAG, "RAM_TEST SUMMARY: %u/%u passed",
             static_cast<unsigned>(ram_passed), static_cast<unsigned>(ram_total));

    std::remove(kDiagCrudTempPath);
    std::remove(kDiagCrudPath);
    LittleFsFileSystem crud_fs(kDiagCrudPath, kDiagCrudTempPath);
    chatai::memory::Store crud_store(crud_fs);
    size_t fs_passed = 0, fs_total = 0;
    auto check_fs = [&](bool ok, const char* name) {
        ++fs_total;
        if (ok) {
            ++fs_passed;
            ESP_LOGI(TAG, "LITTLEFS_TEST PASS: %s", name);
        } else {
            ESP_LOGE(TAG, "LITTLEFS_TEST FAIL: %s", name);
            AppendDiagnosticFailure(failures, name);
        }
    };

    check_fs(crud_store.Upsert({"__chatai_diag_fs", "fact", "created"}) == ESP_OK,
             "create isolated record");
    std::vector<LongTermMemoryRecord> records;
    esp_err_t result = crud_store.ReadAll(records);
    check_fs(result == ESP_OK && records.size() == 1 &&
             records[0].key == "__chatai_diag_fs" && records[0].value == "created",
             "read back isolated record");
    check_fs(crud_store.Upsert({"__chatai_diag_fs", "preference", "updated"}) == ESP_OK,
             "update isolated record");
    records.clear();
    result = crud_store.ReadAll(records);
    check_fs(result == ESP_OK && records.size() == 1 &&
             records[0].kind == "preference" && records[0].value == "updated",
             "verify update");
    check_fs(crud_store.Remove("__chatai_diag_fs") == ESP_OK, "delete isolated record");
    records.clear();
    result = crud_store.ReadAll(records);
    check_fs(result == ESP_OK && records.empty(), "verify delete");
    check_fs(crud_fs.WriteDocumentAtomically("{invalid-json") == ESP_OK,
             "write malformed JSON fixture");
    records.clear();
    check_fs(crud_store.ReadAll(records) == ESP_ERR_INVALID_RESPONSE,
             "reject malformed JSON");
    std::remove(kDiagCrudTempPath);
    std::remove(kDiagCrudPath);
    g_diagnostics.littlefs_passed = fs_passed;
    g_diagnostics.littlefs_total = fs_total;
    ESP_LOGI(TAG, "LITTLEFS_TEST SUMMARY: %u/%u passed",
             static_cast<unsigned>(fs_passed), static_cast<unsigned>(fs_total));

    bool persistence_ok = true;
    bool persistence_pending = false;
    if (ReadMarker(kDiagDonePath, "v1")) {
        g_diagnostics.reboot_status = "PASS";
        std::remove(kDiagPendingPath);
        std::remove(kDiagPendingTempPath);
        std::remove(kDiagPersistTempPath);
        std::remove(kDiagPersistPath);
        ESP_LOGI(TAG, "REBOOT_PERSIST PASS: previously verified on an earlier boot");
    } else if (ReadMarker(kDiagPendingPath, "pending-v1")) {
        LittleFsFileSystem persist_fs(kDiagPersistPath, kDiagPersistTempPath);
        chatai::memory::Store persist_store(persist_fs);
        records.clear();
        result = persist_store.ReadAll(records);
        const bool found = result == ESP_OK &&
            std::any_of(records.begin(), records.end(), [](const auto& record) {
                return record.key == "__chatai_diag_reboot" && record.value == "persist-v1";
            });
        if (found && WriteMarkerAtomically(kDiagDonePath, kDiagDoneTempPath, "v1")) {
            g_diagnostics.reboot_status = "PASS";
            std::remove(kDiagPendingPath);
            std::remove(kDiagPendingTempPath);
            std::remove(kDiagPersistTempPath);
            std::remove(kDiagPersistPath);
            ESP_LOGI(TAG, "REBOOT_PERSIST PASS: isolated record survived reboot");
        } else {
            persistence_ok = false;
            g_diagnostics.reboot_status = "FAIL";
            AppendDiagnosticFailure(failures, "reboot persistence record not verified");
            ESP_LOGE(TAG, "REBOOT_PERSIST FAIL: pending record not verified; fixture retained");
        }
    } else {
        std::remove(kDiagPersistTempPath);
        std::remove(kDiagPersistPath);
        LittleFsFileSystem persist_fs(kDiagPersistPath, kDiagPersistTempPath);
        chatai::memory::Store persist_store(persist_fs);
        const bool record_written =
            persist_store.Upsert({"__chatai_diag_reboot", "fact", "persist-v1"}) == ESP_OK;
        const bool marker_written = record_written &&
            WriteMarkerAtomically(kDiagPendingPath, kDiagPendingTempPath, "pending-v1");
        if (marker_written) {
            persistence_pending = true;
            g_diagnostics.reboot_status = "PENDING";
            ESP_LOGW(TAG, "REBOOT_PERSIST PENDING: restart device once to verify persistence");
        } else {
            persistence_ok = false;
            g_diagnostics.reboot_status = "FAIL";
            AppendDiagnosticFailure(failures, "could not prepare reboot persistence fixture");
            ESP_LOGE(TAG, "REBOOT_PERSIST FAIL: could not prepare isolated fixture");
            std::remove(kDiagPersistTempPath);
            std::remove(kDiagPersistPath);
        }
    }

    const bool all_ok = ram_ok && fs_passed == fs_total && persistence_ok;
    const char* overall = !all_ok ? "FAIL" :
        (persistence_pending ? "PASS_PENDING_REBOOT" : "PASS");
    const char* reboot_status = !persistence_ok ? "FAIL" :
        (persistence_pending ? "PENDING" :
         (ReadMarker(kDiagDonePath, "v1") ? "PASS" : "NOT_REQUIRED"));
    g_diagnostics.completed = true;
    g_diagnostics.overall_status = overall;
    g_diagnostics.failures = failures;
    g_diagnostics.uptime_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    ESP_LOGI(TAG, "DIAGNOSTICS SUMMARY: RAM=%u/%u LittleFS=%u/%u reboot=%s overall=%s",
             static_cast<unsigned>(ram_passed), static_cast<unsigned>(ram_total),
             static_cast<unsigned>(fs_passed), static_cast<unsigned>(fs_total),
             reboot_status, overall);
    ESP_LOGI(TAG, "========== LongTermMemory diagnostics END ==========");
}

void LongTermMemory::GetDiagnosticsStatus(LongTermMemoryDiagnosticsStatus& status) {
    std::lock_guard<std::mutex> lock(g_mutex);
    status = g_diagnostics;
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
