#include "long_term_memory_store.h"

#include <cJSON.h>

#include <algorithm>
#include <cctype>
#include <iterator>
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


std::string NormalizeVietnamese(std::string value) {
    const std::pair<const char*, char> replacements[] = {
        {"á",'a'},{"à",'a'},{"ả",'a'},{"ã",'a'},{"ạ",'a'},{"ă",'a'},{"ắ",'a'},{"ằ",'a'},{"ẳ",'a'},{"ẵ",'a'},{"ặ",'a'},{"â",'a'},{"ấ",'a'},{"ầ",'a'},{"ẩ",'a'},{"ẫ",'a'},{"ậ",'a'},
        {"Á",'a'},{"À",'a'},{"Ả",'a'},{"Ã",'a'},{"Ạ",'a'},{"Ă",'a'},{"Ắ",'a'},{"Ằ",'a'},{"Ẳ",'a'},{"Ẵ",'a'},{"Ặ",'a'},{"Â",'a'},{"Ấ",'a'},{"Ầ",'a'},{"Ẩ",'a'},{"Ẫ",'a'},{"Ậ",'a'},
        {"é",'e'},{"è",'e'},{"ẻ",'e'},{"ẽ",'e'},{"ẹ",'e'},{"ê",'e'},{"ế",'e'},{"ề",'e'},{"ể",'e'},{"ễ",'e'},{"ệ",'e'},
        {"É",'e'},{"È",'e'},{"Ẻ",'e'},{"Ẽ",'e'},{"Ẹ",'e'},{"Ê",'e'},{"Ế",'e'},{"Ề",'e'},{"Ể",'e'},{"Ễ",'e'},{"Ệ",'e'},
        {"í",'i'},{"ì",'i'},{"ỉ",'i'},{"ĩ",'i'},{"ị",'i'},{"Í",'i'},{"Ì",'i'},{"Ỉ",'i'},{"Ĩ",'i'},{"Ị",'i'},
        {"ó",'o'},{"ò",'o'},{"ỏ",'o'},{"õ",'o'},{"ọ",'o'},{"ô",'o'},{"ố",'o'},{"ồ",'o'},{"ổ",'o'},{"ỗ",'o'},{"ộ",'o'},{"ơ",'o'},{"ớ",'o'},{"ờ",'o'},{"ở",'o'},{"ỡ",'o'},{"ợ",'o'},
        {"Ó",'o'},{"Ò",'o'},{"Ỏ",'o'},{"Õ",'o'},{"Ọ",'o'},{"Ô",'o'},{"Ố",'o'},{"Ồ",'o'},{"Ổ",'o'},{"Ỗ",'o'},{"Ộ",'o'},{"Ơ",'o'},{"Ớ",'o'},{"Ờ",'o'},{"Ở",'o'},{"Ỡ",'o'},{"Ợ",'o'},
        {"ú",'u'},{"ù",'u'},{"ủ",'u'},{"ũ",'u'},{"ụ",'u'},{"ư",'u'},{"ứ",'u'},{"ừ",'u'},{"ử",'u'},{"ữ",'u'},{"ự",'u'},
        {"Ú",'u'},{"Ù",'u'},{"Ủ",'u'},{"Ũ",'u'},{"Ụ",'u'},{"Ư",'u'},{"Ứ",'u'},{"Ừ",'u'},{"Ử",'u'},{"Ữ",'u'},{"Ự",'u'},
        {"ý",'y'},{"ỳ",'y'},{"ỷ",'y'},{"ỹ",'y'},{"ỵ",'y'},{"Ý",'y'},{"Ỳ",'y'},{"Ỷ",'y'},{"Ỹ",'y'},{"Ỵ",'y'},{"đ",'d'},{"Đ",'d'}
    };
    for (const auto& replacement : replacements) {
        size_t position = 0;
        const size_t length = std::strlen(replacement.first);
        while ((position = value.find(replacement.first, position)) != std::string::npos) {
            value.replace(position, length, 1, replacement.second);
            ++position;
        }
    }
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

bool ParseNumberAt(const std::string& text, size_t& position, int& value) {
    if (position >= text.size() || !std::isdigit(static_cast<unsigned char>(text[position]))) return false;
    value = 0;
    while (position < text.size() && std::isdigit(static_cast<unsigned char>(text[position]))) {
        value = value * 10 + (text[position] - '0');
        ++position;
        if (value > 9999) return false;
    }
    return true;
}

bool ParseDatePairAt(const std::string& text, size_t start, int& day, int& month) {
    size_t position = start;
    int first = 0, second = 0;
    if (!ParseNumberAt(text, position, first)) return false;
    while (position < text.size() && text[position] == ' ') ++position;
    if (first > 31) {
        if (position >= text.size() ||
            (text[position] != '/' && text[position] != '-' && text[position] != '.')) return false;
        const char separator = text[position++];
        while (position < text.size() && text[position] == ' ') ++position;
        if (!ParseNumberAt(text, position, second) || second < 1 || second > 12) return false;
        while (position < text.size() && text[position] == ' ') ++position;
        if (position >= text.size() || text[position++] != separator) return false;
        while (position < text.size() && text[position] == ' ') ++position;
        int iso_day = 0;
        if (!ParseNumberAt(text, position, iso_day) || iso_day < 1 || iso_day > 31) return false;
        day = iso_day;
        month = second;
        return true;
    }
    if (position < text.size() && (text[position] == '/' || text[position] == '-' || text[position] == '.')) {
        ++position;
    } else if (text.compare(position, 5, "thang") == 0) {
        position += 5;
    } else {
        return false;
    }
    while (position < text.size() && text[position] == ' ') ++position;
    if (!ParseNumberAt(text, position, second)) return false;
    if (first < 1 || first > 31 || second < 1 || second > 12) return false;
    day = first;
    month = second;
    return true;
}

bool FindDatePair(const std::string& text, int& day, int& month) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(text[i])) && ParseDatePairAt(text, i, day, month)) return true;
    }
    return false;
}

bool FindMonthOnly(const std::string& text, int& month) {
    size_t position = 0;
    while ((position = text.find("thang", position)) != std::string::npos) {
        position += 5;
        while (position < text.size() && text[position] == ' ') ++position;
        int value = 0;
        if (ParseNumberAt(text, position, value) && value >= 1 && value <= 12) {
            month = value;
            return true;
        }
    }
    return false;
}

bool ContainsDate(const std::string& text, int wanted_day, int wanted_month) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(text[i]))) continue;
        int day = 0, month = 0;
        if (ParseDatePairAt(text, i, day, month) && month == wanted_month &&
            (wanted_day == 0 || day == wanted_day)) return true;
    }
    if (wanted_day == 0) {
        int month = 0;
        return FindMonthOnly(text, month) && month == wanted_month;
    }
    return false;
}

bool IsSearchStopWord(const std::string& term) {
    static const char* words[] = {
        "ngay","thang","su","kien","co","la","cua","ve","anh","gi","nao",
        "dau","can","nho","khong","cho","nhung","mot","voi","theo","toi","minh",
        "hay","giup","hoi","nay","kia","duoc","em","what","is","the","of",
        "on","any","there","do","you","my","me","a","an","for","and","about",
        "event","events","date","remember"
    };
    return std::any_of(std::begin(words), std::end(words),
        [&](const char* word) { return term == word; });
}

std::vector<std::string> SearchTerms(const std::string& query) {
    std::vector<std::string> terms;
    size_t position = 0;
    while (position < query.size()) {
        while (position < query.size() && !std::isalnum(static_cast<unsigned char>(query[position]))) ++position;
        const size_t start = position;
        while (position < query.size() && std::isalnum(static_cast<unsigned char>(query[position]))) ++position;
        if (position > start) {
            std::string term = query.substr(start, position - start);
            if (term.size() > 1 && !IsSearchStopWord(term) &&
                !std::all_of(term.begin(), term.end(), [](unsigned char ch) { return std::isdigit(ch); })) {
                terms.push_back(std::move(term));
            }
        }
    }
    return terms;
}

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
    if (existing == records.end() && stored.source == "conversation") {
        auto duplicate = std::find_if(records.begin(), records.end(), [&](const auto& item) {
            return NormalizeVietnamese(item.value) == NormalizeVietnamese(stored.value);
        });
        if (duplicate != records.end()) {
            stored.key = duplicate->key;
            stored.kind = duplicate->kind;
            stored.value = duplicate->value;
            stored.source = duplicate->source;
            existing = duplicate;
        }
    }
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


esp_err_t Store::Search(const std::string& query,
                        std::vector<LongTermMemoryRecord>& matches) {
    if (query.empty() || query.size() > 128) return ESP_ERR_INVALID_ARG;
    std::vector<LongTermMemoryRecord> records;
    const esp_err_t result = Load(records);
    if (result != ESP_OK) return result;

    const std::string normalized_query = NormalizeVietnamese(query);
    int wanted_day = 0, wanted_month = 0;
    const bool has_day_month = FindDatePair(normalized_query, wanted_day, wanted_month);
    const bool has_month = !has_day_month && FindMonthOnly(normalized_query, wanted_month);
    const auto terms = SearchTerms(normalized_query);

    matches.clear();
    for (const auto& record : records) {
        const std::string searchable = NormalizeVietnamese(record.key + " " + record.value);
        bool matched = false;
        if (has_day_month || has_month) {
            matched = ContainsDate(searchable, has_day_month ? wanted_day : 0, wanted_month);
        } else if (!terms.empty()) {
            matched = std::all_of(terms.begin(), terms.end(), [&](const auto& term) {
                return searchable.find(term) != std::string::npos;
            });
        }
        if (matched) {
            matches.push_back(record);
            if (matches.size() >= 8) break;
        }
    }
    return ESP_OK;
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
