#include "long_term_memory_store.h"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include <utility>

using chatai::memory::FileSystem;
using chatai::memory::Store;

class MemoryFileSystem final : public FileSystem {
public:
    esp_err_t ReadDocument(std::string& output) override {
        if (read_error != ESP_OK) return read_error;
        if (!exists) return ESP_ERR_NOT_FOUND;
        output = document;
        return ESP_OK;
    }

    esp_err_t WriteDocumentAtomically(const std::string& input) override {
        if (fail_write || fail_replace) return ESP_FAIL;
        document = input;
        exists = true;
        return ESP_OK;
    }

    void Seed(std::string input) {
        document = std::move(input);
        exists = true;
    }

    std::string document;
    bool exists = false;
    esp_err_t read_error = ESP_OK;
    bool fail_write = false;
    bool fail_replace = false;
};

static LongTermMemoryRecord Record(std::string key, std::string value,
                                   std::string kind = "fact") {
    return {std::move(key), std::move(kind), std::move(value)};
}


static void TestVietnameseDateSearch() {
    MemoryFileSystem fs;
    Store store(fs);
    assert(store.Upsert(Record("birthday",
        "Ngày 1 tháng 2 (01/02): sinh nhật vợ bạn của anh; năm chưa xác định",
        "event")) == ESP_OK);

    std::vector<LongTermMemoryRecord> matches;
    assert(store.Search("Ngày 1 tháng 2 có sự kiện gì?", matches) == ESP_OK);
    assert(matches.size() == 1 && matches[0].key == "birthday");
    assert(store.Search("01/02", matches) == ESP_OK && matches.size() == 1);
    assert(store.Search("ngay 1 thang 2", matches) == ESP_OK && matches.size() == 1);
    assert(store.Search("Đầu tháng 2 có ngày gì cần nhớ không?", matches) == ESP_OK && matches.size() == 1);
    assert(store.Search("sinh nhat vo ban", matches) == ESP_OK && matches.size() == 1);
    assert(store.Search("Sinh nhật vợ thằng bạn tôi là ngày nào?", matches) == ESP_OK && matches.size() == 1);
}

static void TestIsoDateSearch() {
    MemoryFileSystem fs;
    Store store(fs);
    assert(store.Upsert(Record("iso_birthday", "2026-02-01: birthday", "event")) == ESP_OK);
    std::vector<LongTermMemoryRecord> matches;
    assert(store.Search("ngày 1 tháng 2", matches) == ESP_OK);
    assert(matches.size() == 1 && matches[0].key == "iso_birthday");
}

static void TestConversationDuplicateContentDoesNotCreateAnotherRecord() {
    MemoryFileSystem fs;
    Store store(fs);
    auto manual = Record("manual_birthday", "Ngày 1 tháng 2 là sinh nhật bạn", "event");
    manual.source = "manual";
    assert(store.Upsert(manual) == ESP_OK);

    auto remembered = Record("ai_generated_key", "ngay 1 thang 2 la sinh nhat ban", "fact");
    remembered.source = "conversation";
    assert(store.Upsert(remembered) == ESP_OK);

    std::vector<LongTermMemoryRecord> records;
    assert(store.ReadAll(records) == ESP_OK && records.size() == 1);
    assert(records[0].key == "manual_birthday");
    assert(records[0].source == "manual");
    assert(records[0].value == manual.value);
}

static void TestCreateReadUpdateRemove() {
    MemoryFileSystem fs;
    Store store(fs);
    std::vector<LongTermMemoryRecord> records;

    assert(store.ReadAll(records) == ESP_OK);
    assert(records.empty());
    assert(store.Upsert(Record("city", "HCMC")) == ESP_OK);
    assert(store.ReadAll(records) == ESP_OK);
    assert(records.size() == 1 && records[0].value == "HCMC");

    assert(store.Upsert(Record("city", "Da Nang", "preference")) == ESP_OK);
    assert(store.ReadAll(records) == ESP_OK);
    assert(records.size() == 1);
    assert(records[0].value == "Da Nang");
    assert(records[0].kind == "preference");

    assert(store.Remove("city") == ESP_OK);
    assert(store.ReadAll(records) == ESP_OK && records.empty());
    assert(store.Remove("city") == ESP_ERR_NOT_FOUND);
}


static void TestEventKindAndMetadata() {
    MemoryFileSystem fs;
    Store store(fs);
    auto event = Record("event_birthday_0201",
                        "Ngày 1 tháng 2 (01/02): sinh nhật vợ bạn; năm chưa xác định",
                        "event");
    event.source = "conversation";
    event.created_at = 1790899200;
    assert(store.Upsert(event) == ESP_OK);

    std::vector<LongTermMemoryRecord> records;
    assert(store.ReadAll(records) == ESP_OK && records.size() == 1);
    assert(records[0].kind == "event");
    assert(records[0].source == "conversation");
    assert(records[0].created_at == event.created_at);

    auto edited = event;
    edited.value = "Ngày 1 tháng 2 (01/02): sinh nhật vợ bạn thân";
    edited.source = "manual";
    assert(store.Upsert(edited) == ESP_OK);
    assert(store.ReadAll(records) == ESP_OK && records.size() == 1);
    assert(records[0].created_at == event.created_at);
    assert(records[0].source == "manual");
    assert(records[0].value == edited.value);
}

static void TestLegacyRecordsRemainReadable() {
    MemoryFileSystem fs;
    fs.Seed(R"({"schema":1,"records":[{"key":"old","kind":"fact","value":"legacy value"}]})");
    Store store(fs);
    std::vector<LongTermMemoryRecord> records;
    assert(store.ReadAll(records) == ESP_OK && records.size() == 1);
    assert(records[0].source == "legacy");
    assert(records[0].created_at == 0 && records[0].updated_at == 0);
}

static void TestPersistenceAcrossStoreInstances() {
    MemoryFileSystem fs;
    Store first_boot(fs);
    assert(first_boot.Upsert(Record("persist", "survives")) == ESP_OK);

    Store after_reboot(fs);
    std::vector<LongTermMemoryRecord> records;
    assert(after_reboot.ReadAll(records) == ESP_OK);
    assert(records.size() == 1 && records[0].value == "survives");
}

static void TestInvalidRecordsAndBoundaries() {
    MemoryFileSystem fs;
    Store store(fs);

    assert(store.Upsert(Record("", "value")) == ESP_ERR_INVALID_ARG);
    assert(store.Upsert(Record("key", "")) == ESP_ERR_INVALID_ARG);
    assert(store.Upsert(Record("key", "value", "unknown")) == ESP_ERR_INVALID_ARG);
    assert(store.Upsert(Record("key", std::string("value\0hidden", 12))) == ESP_ERR_INVALID_ARG);
    assert(store.Remove(std::string("x\0y", 3)) == ESP_ERR_NOT_FOUND);

    assert(store.Upsert(Record(std::string(64, 'k'), "v")) == ESP_OK);
    assert(store.Upsert(Record(std::string(65, 'k'), "v")) == ESP_ERR_INVALID_ARG);
    assert(store.Upsert(Record("value-limit", std::string(768, 'v'))) == ESP_OK);
    assert(store.Upsert(Record("value-too-long", std::string(769, 'v'))) == ESP_ERR_INVALID_ARG);
}

static void TestRecordLimit() {
    MemoryFileSystem fs;
    Store store(fs);
    for (int i = 0; i < 64; ++i) {
        assert(store.Upsert(Record("k" + std::to_string(i), "v")) == ESP_OK);
    }
    assert(store.Upsert(Record("overflow", "v")) == ESP_ERR_NO_MEM);

    std::vector<LongTermMemoryRecord> records;
    assert(store.ReadAll(records) == ESP_OK);
    assert(records.size() == 64);
}

static void TestMalformedAndDuplicateDocuments() {
    MemoryFileSystem fs;
    Store store(fs);
    std::vector<LongTermMemoryRecord> records{Record("sentinel", "unchanged")};

    fs.Seed("{\"schema\":1,\"records\":[");
    assert(store.ReadAll(records) == ESP_ERR_INVALID_RESPONSE);
    assert(records.size() == 1 && records[0].key == "sentinel");
    assert(store.Upsert(Record("new", "value")) == ESP_ERR_INVALID_RESPONSE);

    fs.Seed("{\"schema\":1,\"records\":["
            "{\"key\":\"same\",\"kind\":\"fact\",\"value\":\"one\"},"
            "{\"key\":\"same\",\"kind\":\"fact\",\"value\":\"two\"}]}");
    assert(store.ReadAll(records) == ESP_ERR_INVALID_RESPONSE);
}

static void TestDocumentLimit() {
    {
        MemoryFileSystem oversized_fs;
        Store oversized_store(oversized_fs);
        oversized_fs.Seed(std::string(64 * 1024 + 1, ' '));
        std::vector<LongTermMemoryRecord> records;
        assert(oversized_store.ReadAll(records) == ESP_ERR_INVALID_SIZE);
    }

    MemoryFileSystem fs;
    Store store(fs);
    assert(store.Upsert(Record("anchor", "kept")) == ESP_OK);
    esp_err_t result = ESP_OK;
    for (int i = 0; i < 64 && result == ESP_OK; ++i) {
        const std::string committed_before_attempt = fs.document;
        result = store.Upsert(Record("quoted" + std::to_string(i),
                                     std::string(768, '"')));
        if (result != ESP_OK) assert(fs.document == committed_before_attempt);
    }
    assert(result == ESP_ERR_INVALID_SIZE);
}

static void TestReadFailurePropagatesWithoutOverwriting() {
    MemoryFileSystem fs;
    Store store(fs);
    fs.Seed("{\"schema\":1,\"records\":[]}");
    fs.read_error = ESP_FAIL;

    std::vector<LongTermMemoryRecord> records{Record("sentinel", "unchanged")};
    assert(store.ReadAll(records) == ESP_FAIL);
    assert(records.size() == 1 && records[0].key == "sentinel");
    assert(store.Upsert(Record("new", "value")) == ESP_FAIL);
    assert(fs.document == "{\"schema\":1,\"records\":[]}");
}

static void TestWriteAndReplaceFailuresPreserveCommittedData() {
    MemoryFileSystem fs;
    Store store(fs);
    assert(store.Upsert(Record("stable", "old")) == ESP_OK);
    const std::string committed = fs.document;

    fs.fail_write = true;
    assert(store.Upsert(Record("stable", "new")) == ESP_FAIL);
    assert(fs.document == committed);

    fs.fail_write = false;
    fs.fail_replace = true;
    assert(store.Upsert(Record("stable", "new")) == ESP_FAIL);
    assert(fs.document == committed);

    fs.fail_replace = false;
    std::vector<LongTermMemoryRecord> records;
    assert(store.ReadAll(records) == ESP_OK);
    assert(records.size() == 1 && records[0].value == "old");
}

int main() {
    TestCreateReadUpdateRemove();
    TestVietnameseDateSearch();
    TestIsoDateSearch();
    TestConversationDuplicateContentDoesNotCreateAnotherRecord();
    TestPersistenceAcrossStoreInstances();
    TestEventKindAndMetadata();
    TestLegacyRecordsRemainReadable();
    TestInvalidRecordsAndBoundaries();
    TestRecordLimit();
    TestMalformedAndDuplicateDocuments();
    TestDocumentLimit();
    TestReadFailurePropagatesWithoutOverwriting();
    TestWriteAndReplaceFailuresPreserveCommittedData();
    std::cout << "LongTermMemoryStore host tests: PASS\n";
    return 0;
}
