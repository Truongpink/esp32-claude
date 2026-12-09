#pragma once

#include "long_term_memory.h"

#include <esp_err.h>

#include <string>

namespace chatai::memory {

class FileSystem {
public:
    virtual ~FileSystem() = default;

    // Returns ESP_ERR_NOT_FOUND when the document does not exist.
    virtual esp_err_t ReadDocument(std::string& document) = 0;

    // Must replace the committed document atomically. On failure, the previous
    // committed document must remain readable.
    virtual esp_err_t WriteDocumentAtomically(const std::string& document) = 0;
};

class Store {
public:
    explicit Store(FileSystem& filesystem) : filesystem_(filesystem) {}

    static bool IsValidRecord(const LongTermMemoryRecord& record);
    static bool IsValidKey(const std::string& key);

    esp_err_t Upsert(const LongTermMemoryRecord& record);
    esp_err_t ReadAll(std::vector<LongTermMemoryRecord>& records);
    esp_err_t Search(const std::string& query, std::vector<LongTermMemoryRecord>& matches);
    esp_err_t Remove(const std::string& key);

private:
    esp_err_t Load(std::vector<LongTermMemoryRecord>& records);
    esp_err_t Save(const std::vector<LongTermMemoryRecord>& records);

    FileSystem& filesystem_;
};

}  // namespace chatai::memory
