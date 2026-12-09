#include "long_term_memory_store.h"

#include <cJSON.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <utility>
#include <vector>

namespace chatai::memory {
namespace {
constexpr size_t kMaxRecords = 64;
constexpr size_t kMaxKeyBytes = 64;
constexpr size_t kMaxValueBytes = 768;
constexpr size_t kMaxDocumentBytes = 64 * 1024;

bool IsAllowedKind(const std::string& kind) {
    return kind == "fact" || kind == "preference" || kind == "summary" || kind == "event";
}
}  // namespace

bool Store::IsValidRecord(const LongTermMemoryRecord& record) {
    return !record.key.empty() &&
           record.key.size() <= kMaxKeyBytes &&
           record.key.find('\0') == std::string::npos &&
           IsAllowedKind(record.kind) &&
           !record.value.empty() &&
           record.value.size() <= kMaxValueBytes &&
           record.value.find('\0') == std::string::npos;
}

bool Store::IsValidKey(const std::string& key) {
    return !key.empty() && key.size() <= kMaxKeyBytes;
}

esp_err_t Store::Load(std::vector<LongTermMemoryRecord>& records) {
    std::string document;
    const esp_err_t read_result = filesystem_.ReadDocument(document);
    if (read_result == ESP_ERR_NOT_FOUND) {
        records.clear();
        return ESP_OK;
    }
    if (read_result != ESP_OK) return read_result;
    if (document.empty() || document.size() > kMaxDocumentBytes) return ESP_ERR_INVALID_SIZE;
    if (document.find('\0') != std::string::npos) return ESP_ERR_INVALID_RESPONSE;

    cJSON* root = cJSON_Parse(document.c_str());
    if (root == nullptr) return ESP_ERR_INVALID_RESPONSE;

    esp_err_t result = ESP_OK;
    const cJSON* schema = cJSON_GetObjectItemCaseSensitive(root, "schema");
    const cJSON* array = cJSON_GetObjectItemCaseSensitive(root, "records");
    if (!cJSON_IsNumber(schema) || schema->valueint != 1 || !cJSON_IsArray(array)) {
        result = ESP_ERR_INVALID_RESPONSE;
    } else if (static_cast<size_t>(cJSON_GetArraySize(array)) > kMaxRecords) {
        result = ESP_ERR_INVALID_SIZE;
    } else {
        std::vector<LongTermMemoryRecord> loaded;
        loaded.reserve(static_cast<size_t>(cJSON_GetArraySize(array)));
        const cJSON* item = nullptr;
        cJSON_ArrayForEach(item, array) {
            if (!cJSON_IsObject(item)) {
                result = ESP_ERR_INVALID_RESPONSE;
                break;
            }
            const cJSON* key = cJSON_GetObjectItemCaseSensitive(item, "key");
            const cJSON* kind = cJSON_GetObjectItemCaseSensitive(item, "kind");
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(item, "value");
            if (!cJSON_IsString(key) || !cJSON_IsString(kind) || !cJSON_IsString(value)) {
                result = ESP_ERR_INVALID_RESPONSE;
                break;
            }

            LongTermMemoryRecord record{key->valuestring, kind->valuestring, value->valuestring};
            record.source = "legacy";
            const cJSON* source = cJSON_GetObjectItemCaseSensitive(item, "source");
            const cJSON* created_at = cJSON_GetObjectItemCaseSensitive(item, "created_at");
            const cJSON* updated_at = cJSON_GetObjectItemCaseSensitive(item, "updated_at");
            if (cJSON_IsString(source) && source->valuestring != nullptr) record.source = source->valuestring;
            if (cJSON_IsNumber(created_at) && created_at->valuedouble >= 0)
                record.created_at = static_cast<uint64_t>(created_at->valuedouble);
            if (cJSON_IsNumber(updated_at) && updated_at->valuedouble >= 0)
                record.updated_at = static_cast<uint64_t>(updated_at->valuedouble);
            if (!IsValidRecord(record) ||
                std::any_of(loaded.begin(), loaded.end(), [&](const auto& existing) {
                    return existing.key == record.key;
                })) {
                result = ESP_ERR_INVALID_RESPONSE;
                break;
            }
            loaded.push_back(std::move(record));
        }
        if (result == ESP_OK) records = std::move(loaded);
    }

    cJSON_Delete(root);
    return result;
}

esp_err_t Store::Save(const std::vector<LongTermMemoryRecord>& records) {
    if (records.size() > kMaxRecords) return ESP_ERR_NO_MEM;

    cJSON* root = cJSON_CreateObject();
    cJSON* array = cJSON_CreateArray();
    if (root == nullptr || array == nullptr) {
        cJSON_Delete(root);
        cJSON_Delete(array);
        return ESP_ERR_NO_MEM;
    }

    bool json_ok = cJSON_AddNumberToObject(root, "schema", 1) != nullptr;
    for (const auto& record : records) {
        if (!IsValidRecord(record)) {
            json_ok = false;
            break;
        }
        cJSON* item = cJSON_CreateObject();
        if (item == nullptr ||
            cJSON_AddStringToObject(item, "key", record.key.c_str()) == nullptr ||
            cJSON_AddStringToObject(item, "kind", record.kind.c_str()) == nullptr ||
            cJSON_AddStringToObject(item, "value", record.value.c_str()) == nullptr ||
            cJSON_AddStringToObject(item, "source", record.source.c_str()) == nullptr ||
            cJSON_AddNumberToObject(item, "created_at", static_cast<double>(record.created_at)) == nullptr ||
            cJSON_AddNumberToObject(item, "updated_at", static_cast<double>(record.updated_at)) == nullptr) {
            cJSON_Delete(item);
            json_ok = false;
            break;
        }
        if (!cJSON_AddItemToArray(array, item)) {
            cJSON_Delete(item);
            json_ok = false;
            break;
        }
    }

    if (json_ok && cJSON_AddItemToObject(root, "records", array)) {
        array = nullptr;
    } else {
        json_ok = false;
    }

    char* serialized = json_ok ? cJSON_PrintUnformatted(root) : nullptr;
    cJSON_Delete(root);
    cJSON_Delete(array);
    if (serialized == nullptr) return ESP_ERR_NO_MEM;

    const size_t length = std::strlen(serialized);
    if (length == 0 || length > kMaxDocumentBytes) {
        cJSON_free(serialized);
        return ESP_ERR_INVALID_SIZE;
    }

    const std::string document(serialized, length);
    cJSON_free(serialized);
    return filesystem_.WriteDocumentAtomically(document);
}

esp_err_t Store::Upsert(const LongTermMemoryRecord& record) {
    if (!IsValidRecord(record)) return ESP_ERR_INVALID_ARG;

    std::vector<LongTermMemoryRecord> records;
    esp_err_t result = Load(records);
    if (result != ESP_OK) return result;

    LongTermMemoryRecord stored = record;
    const std::time_t now = std::time(nullptr);
    const uint64_t timestamp = now >= 1700000000 ? static_cast<uint64_t>(now) : 0;
    auto existing = std::find_if(records.begin(), records.end(), [&](const auto& item) {
        return item.key == stored.key;
    });
    if (existing == records.end()) {
        if (records.size() >= kMaxRecords) return ESP_ERR_NO_MEM;
        if (stored.created_at == 0) stored.created_at = timestamp;
        stored.updated_at = timestamp;
        records.push_back(std::move(stored));
    } else {
        if (stored.created_at == 0) stored.created_at = existing->created_at != 0 ? existing->created_at : timestamp;
        stored.updated_at = timestamp;
        *existing = std::move(stored);
    }
    return Save(records);
}

esp_err_t Store::ReadAll(std::vector<LongTermMemoryRecord>& records) {
    std::vector<LongTermMemoryRecord> loaded;
    const esp_err_t result = Load(loaded);
    if (result == ESP_OK) records = std::move(loaded);
    return result;
}

esp_err_t Store::Remove(const std::string& key) {
    if (!IsValidKey(key)) {
        return ESP_ERR_INVALID_ARG;
    }

    std::vector<LongTermMemoryRecord> records;
    esp_err_t result = Load(records);
    if (result != ESP_OK) return result;

    const auto existing = std::find_if(records.begin(), records.end(), [&](const auto& item) {
        return item.key == key;
    });
    if (existing == records.end()) return ESP_ERR_NOT_FOUND;

    records.erase(existing);
    return Save(records);
}

}  // namespace chatai::memory
