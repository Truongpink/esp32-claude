#include "prompt_store.h"

#include <esp_efuse.h>
#include <esp_flash.h>
#include <esp_log.h>
#include <esp_partition.h>
#include "sdkconfig.h"
#include <esp_heap_caps.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <vector>

#if CONFIG_PARTITION_TABLE_OFFSET != 0x8000
#error "Prompt Store requires the approved partition table offset 0x8000"
#endif

namespace {
constexpr char TAG[] = "PromptStore";
constexpr uint32_t kRegionStart = 0x10000;
constexpr uint32_t kRegionEnd = 0x20000;
constexpr uint32_t kSectorSize = 0x1000;
constexpr uint32_t kSlotSize = 0x3000;
constexpr uint32_t kJournalAddress = 0x1C000;
constexpr uint32_t kMetadataAddress = 0x1F000;
constexpr uint32_t kSlotMagic = 0x31505443;     // "CTP1"
constexpr uint32_t kJournalMagic = 0x314A5443;  // "CTJ1"
constexpr uint32_t kMetadataMagic = 0x314D5443; // "CTM1"
constexpr uint32_t kCommitMagic = 0x31435443;   // "CTC1"
constexpr uint16_t kFormatVersion = 1;
constexpr size_t kHeaderSize = 32;
constexpr size_t kWriteAlignment = 16;

constexpr std::array<uint32_t, 4> kSlotAddresses = {
    0x10000, 0x13000, 0x16000, 0x19000
};

#pragma pack(push, 1)
struct SlotHeader {
    uint32_t magic;
    uint16_t version;
    uint8_t profile;
    uint8_t flags;
    uint32_t length;
    uint32_t payload_crc;
    uint32_t header_crc;
    uint8_t reserved[12];
};

struct TransactionRecord {
    uint32_t magic;
    uint16_t version;
    uint8_t profile;
    uint8_t old_valid;
    uint32_t old_length;
    uint32_t old_crc;
    uint32_t new_length;
    uint32_t new_crc;
    uint32_t record_crc;
    uint8_t reserved[4];
};

struct CommitRecord {
    uint32_t magic;
    uint16_t version;
    uint8_t profile;
    uint8_t state;
    uint32_t new_length;
    uint32_t new_crc;
    uint32_t record_crc;
    uint8_t reserved[12];
};
#pragma pack(pop)

static_assert(sizeof(SlotHeader) == kHeaderSize, "Unexpected Prompt Store header size");
static_assert(sizeof(TransactionRecord) == 32, "Unexpected transaction record size");
static_assert(sizeof(CommitRecord) == 32, "Unexpected commit record size");

std::mutex g_store_mutex;
bool g_layout_checked = false;
esp_err_t g_layout_result = ESP_ERR_INVALID_STATE;
const esp_partition_t* g_prompt_partition = nullptr;

size_t AlignWrite(size_t value) {
    return (value + kWriteAlignment - 1) & ~(kWriteAlignment - 1);
}

uint32_t Crc32(const void* data, size_t length) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

bool IsErased(const void* data, size_t length) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    return std::all_of(bytes, bytes + length, [](uint8_t value) { return value == 0xFF; });
}

int ProfileIndex(const char* profile) {
    if (profile == nullptr) return -1;
    if (std::strcmp(profile, "main") == 0) return 0;
    if (std::strcmp(profile, "english") == 0) return 1;
    if (std::strcmp(profile, "chinese") == 0) return 2;
    if (std::strcmp(profile, "custom") == 0) return 3;
    return -1;
}

bool FlashEncrypted() {
    return esp_efuse_is_flash_encryption_enabled();
}

esp_err_t ReadFlash(uint32_t address, void* output, size_t length) {
    if (length == 0) return ESP_OK;
    if (g_prompt_partition == nullptr || address < kRegionStart ||
        static_cast<uint64_t>(address) + length > kRegionEnd) {
        return ESP_ERR_INVALID_ARG;
    }
    auto* scratch = static_cast<uint8_t*>(
        heap_caps_malloc(512, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (scratch == nullptr) return ESP_ERR_NO_MEM;

    auto* destination = static_cast<uint8_t*>(output);
    const bool encrypted = FlashEncrypted();
    esp_err_t result = ESP_OK;
    for (size_t offset = 0; offset < length; offset += 512) {
        const size_t chunk = std::min<size_t>(512, length - offset);
        result = encrypted
            ? esp_flash_read_encrypted(nullptr, address + offset, scratch, static_cast<uint32_t>(chunk))
            : esp_partition_read(g_prompt_partition, address - kRegionStart + offset,
                                 scratch, chunk);
        if (result != ESP_OK) break;
        std::memcpy(destination + offset, scratch, chunk);
    }
    heap_caps_free(scratch);
    return result;
}

esp_err_t WriteFlash(uint32_t address, const void* data, size_t length) {
    if (length == 0) return ESP_OK;
    if (g_prompt_partition == nullptr || address < kRegionStart ||
        static_cast<uint64_t>(address) + length > kRegionEnd ||
        (address % kWriteAlignment) != 0 || (length % kWriteAlignment) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    auto* scratch = static_cast<uint8_t*>(
        heap_caps_malloc(512, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (scratch == nullptr) return ESP_ERR_NO_MEM;

    const auto* source = static_cast<const uint8_t*>(data);
    const bool encrypted = FlashEncrypted();
    esp_err_t result = ESP_OK;
    for (size_t offset = 0; offset < length; offset += 512) {
        const size_t chunk = std::min<size_t>(512, length - offset);
        std::memcpy(scratch, source + offset, chunk);
        result = encrypted
            ? esp_flash_write_encrypted(nullptr, address + offset, scratch, static_cast<uint32_t>(chunk))
            : esp_partition_write(g_prompt_partition, address - kRegionStart + offset,
                                  scratch, chunk);
        if (result != ESP_OK) break;
    }
    heap_caps_free(scratch);
    return result;
}

esp_err_t EraseRange(uint32_t address, uint32_t length) {
    if ((address % kSectorSize) != 0 || (length % kSectorSize) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g_prompt_partition == nullptr || address < kRegionStart ||
        static_cast<uint64_t>(address) + length > kRegionEnd) {
        return ESP_ERR_INVALID_ARG;
    }
    for (uint32_t offset = 0; offset < length; offset += kSectorSize) {
        const esp_err_t result = esp_partition_erase_range(
            g_prompt_partition, address - kRegionStart + offset, kSectorSize);
        if (result != ESP_OK) return result;
    }
    return ESP_OK;
}

esp_err_t ValidateLayout() {
    uint32_t flash_size = 0;
    esp_err_t result = esp_flash_get_physical_size(nullptr, &flash_size);
    if (result != ESP_OK) return result;
    if (flash_size < kRegionEnd) return ESP_ERR_INVALID_SIZE;

    bool found_phy = false;
    bool found_ota0 = false;
    bool found_any_partition = false;
    auto iterator = esp_partition_find(ESP_PARTITION_TYPE_ANY,
                                       ESP_PARTITION_SUBTYPE_ANY, nullptr);
    while (iterator != nullptr) {
        const esp_partition_t* partition = esp_partition_get(iterator);
        if (partition != nullptr) {
            found_any_partition = true;
            const uint64_t start = partition->address;
            const uint64_t end = start + partition->size;
            if (start < kRegionEnd && end > kRegionStart) {
                ESP_LOGE(TAG, "Prompt Store disabled: partition %s overlaps reserved region",
                         partition->label);
                esp_partition_iterator_release(iterator);
                return ESP_ERR_INVALID_STATE;
            }
            if (std::strcmp(partition->label, "phy_init") == 0) {
                found_phy = start == 0xF000 && end == kRegionStart;
            } else if (std::strcmp(partition->label, "ota_0") == 0) {
                found_ota0 = start == kRegionEnd;
            }
        }
        iterator = esp_partition_next(iterator);
    }
    esp_partition_iterator_release(iterator);
    if (!found_any_partition || !found_phy || !found_ota0) {
        ESP_LOGE(TAG, "Prompt Store disabled: expected partition boundaries were not found");
        return ESP_ERR_INVALID_STATE;
    }

    result = esp_partition_register_external(
        nullptr, kRegionStart, kRegionEnd - kRegionStart, "prompt_runtime",
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_UNDEFINED, &g_prompt_partition);
    if (result != ESP_OK || g_prompt_partition == nullptr) {
        ESP_LOGE(TAG, "Prompt Store disabled: dynamic partition registration failed (%s)",
                 esp_err_to_name(result));
        return result == ESP_OK ? ESP_ERR_INVALID_STATE : result;
    }
    if (g_prompt_partition->erase_size != kSectorSize) {
        esp_partition_deregister_external(g_prompt_partition);
        g_prompt_partition = nullptr;
        ESP_LOGE(TAG, "Prompt Store disabled: unexpected runtime partition erase size");
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Flash region 0x%08lx-0x%08lx registered and validated; encryption=%s",
             static_cast<unsigned long>(kRegionStart),
             static_cast<unsigned long>(kRegionEnd),
             FlashEncrypted() ? "enabled" : "disabled");
    return ESP_OK;
}

esp_err_t EnsureLayout() {
    if (!g_layout_checked) {
        g_layout_result = ValidateLayout();
        g_layout_checked = true;
    }
    return g_layout_result;
}

SlotHeader MakeSlotHeader(uint32_t magic, uint8_t profile, const std::string& value) {
    SlotHeader header{};
    header.magic = magic;
    header.version = kFormatVersion;
    header.profile = profile;
    header.flags = 0;
    header.length = static_cast<uint32_t>(value.size());
    header.payload_crc = Crc32(value.data(), value.size());
    header.header_crc = 0;
    std::memset(header.reserved, 0, sizeof(header.reserved));
    header.header_crc = Crc32(&header, sizeof(header));
    return header;
}

bool ValidSlotHeader(SlotHeader header, uint32_t magic, uint8_t profile) {
    const uint32_t expected_crc = header.header_crc;
    header.header_crc = 0;
    return header.magic == magic &&
           header.version == kFormatVersion &&
           header.profile == profile &&
           header.length <= PromptStore::kMaxPromptBytes &&
           expected_crc == Crc32(&header, sizeof(header));
}

esp_err_t ReadSlotAt(uint32_t address, uint32_t magic, uint8_t profile,
                     std::string& value, bool& found) {
    found = false;
    SlotHeader header{};
    esp_err_t result = ReadFlash(address, &header, sizeof(header));
    if (result != ESP_OK) return result;
    if (IsErased(&header, sizeof(header))) return ESP_OK;
    if (!ValidSlotHeader(header, magic, profile)) return ESP_ERR_INVALID_CRC;

    const size_t padded_length = AlignWrite(header.length);
    std::vector<uint8_t> payload(padded_length, 0xFF);
    if (padded_length > 0) {
        result = ReadFlash(address + sizeof(header), payload.data(), padded_length);
        if (result != ESP_OK) return result;
    }
    if (Crc32(payload.data(), header.length) != header.payload_crc) {
        return ESP_ERR_INVALID_CRC;
    }
    if (header.length == 0) {
        value.clear();
    } else {
        value.assign(reinterpret_cast<const char*>(payload.data()), header.length);
    }
    found = true;
    return ESP_OK;
}

esp_err_t WriteSlotAt(uint32_t address, uint32_t magic, uint8_t profile,
                      const std::string& value) {
    if (value.size() > PromptStore::kMaxPromptBytes ||
        value.find('\0') != std::string::npos) {
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t padded_length = AlignWrite(value.size());
    const size_t total_length = sizeof(SlotHeader) + padded_length;
    if (total_length > kSlotSize) return ESP_ERR_INVALID_SIZE;

    esp_err_t result = EraseRange(address, kSlotSize);
    if (result != ESP_OK) return result;

    std::vector<uint8_t> record(total_length, 0xFF);
    const SlotHeader header = MakeSlotHeader(magic, profile, value);
    std::memcpy(record.data(), &header, sizeof(header));
    if (!value.empty()) {
        std::memcpy(record.data() + sizeof(header), value.data(), value.size());
    }
    return WriteFlash(address, record.data(), record.size());
}

TransactionRecord MakeTransaction(uint8_t profile, bool old_valid,
                                  const std::string& old_value,
                                  const std::string& new_value) {
    TransactionRecord record{};
    record.magic = kMetadataMagic;
    record.version = kFormatVersion;
    record.profile = profile;
    record.old_valid = old_valid ? 1 : 0;
    record.old_length = old_valid ? static_cast<uint32_t>(old_value.size()) : 0;
    record.old_crc = old_valid ? Crc32(old_value.data(), old_value.size()) : 0;
    record.new_length = static_cast<uint32_t>(new_value.size());
    record.new_crc = Crc32(new_value.data(), new_value.size());
    record.record_crc = 0;
    std::memset(record.reserved, 0, sizeof(record.reserved));
    record.record_crc = Crc32(&record, sizeof(record));
    return record;
}

bool ValidTransaction(TransactionRecord record) {
    const uint32_t expected_crc = record.record_crc;
    record.record_crc = 0;
    return record.magic == kMetadataMagic &&
           record.version == kFormatVersion &&
           record.profile < kSlotAddresses.size() &&
           record.old_valid <= 1 &&
           record.old_length <= PromptStore::kMaxPromptBytes &&
           record.new_length <= PromptStore::kMaxPromptBytes &&
           (record.old_valid || record.old_length == 0) &&
           expected_crc == Crc32(&record, sizeof(record));
}

CommitRecord MakeCommit(const TransactionRecord& transaction) {
    CommitRecord record{};
    record.magic = kCommitMagic;
    record.version = kFormatVersion;
    record.profile = transaction.profile;
    record.state = 1;
    record.new_length = transaction.new_length;
    record.new_crc = transaction.new_crc;
    record.record_crc = 0;
    std::memset(record.reserved, 0, sizeof(record.reserved));
    record.record_crc = Crc32(&record, sizeof(record));
    return record;
}

bool ValidCommit(CommitRecord record, const TransactionRecord& transaction) {
    const uint32_t expected_crc = record.record_crc;
    record.record_crc = 0;
    return record.magic == kCommitMagic &&
           record.version == kFormatVersion &&
           record.profile == transaction.profile &&
           record.state == 1 &&
           record.new_length == transaction.new_length &&
           record.new_crc == transaction.new_crc &&
           expected_crc == Crc32(&record, sizeof(record));
}

esp_err_t ReadTransaction(TransactionRecord& transaction, bool& found) {
    found = false;
    esp_err_t result = ReadFlash(kMetadataAddress, &transaction, sizeof(transaction));
    if (result != ESP_OK) return result;
    if (IsErased(&transaction, sizeof(transaction))) return ESP_OK;
    if (!ValidTransaction(transaction)) return ESP_ERR_INVALID_CRC;
    found = true;
    return ESP_OK;
}

esp_err_t ReadCommit(const TransactionRecord& transaction, bool& committed) {
    committed = false;
    CommitRecord record{};
    esp_err_t result = ReadFlash(kMetadataAddress + 64, &record, sizeof(record));
    if (result != ESP_OK) return result;
    if (IsErased(&record, sizeof(record))) return ESP_OK;
    committed = ValidCommit(record, transaction);
    return ESP_OK;
}

esp_err_t ReadJournal(const TransactionRecord& transaction, std::string& old_value) {
    bool found = false;
    esp_err_t result = ReadSlotAt(kJournalAddress, kJournalMagic,
                                  transaction.profile, old_value, found);
    if (result != ESP_OK) return result;
    if (!found || old_value.size() != transaction.old_length ||
        Crc32(old_value.data(), old_value.size()) != transaction.old_crc) {
        return ESP_ERR_INVALID_CRC;
    }
    return ESP_OK;
}

esp_err_t ClearTransaction() {
    esp_err_t result = EraseRange(kMetadataAddress, kSectorSize);
    if (result != ESP_OK) return result;
    return EraseRange(kJournalAddress, kSlotSize);
}

esp_err_t RestoreTransaction(const TransactionRecord& transaction) {
    const uint32_t slot_address = kSlotAddresses[transaction.profile];
    esp_err_t result = ESP_OK;
    if (transaction.old_valid) {
        std::string old_value;
        result = ReadJournal(transaction, old_value);
        if (result != ESP_OK) return result;
        result = WriteSlotAt(slot_address, kSlotMagic, transaction.profile, old_value);
        if (result != ESP_OK) return result;
        std::string verified;
        bool found = false;
        result = ReadSlotAt(slot_address, kSlotMagic, transaction.profile, verified, found);
        if (result != ESP_OK || !found || verified != old_value) {
            return result == ESP_OK ? ESP_ERR_INVALID_CRC : result;
        }
    } else {
        result = EraseRange(slot_address, kSlotSize);
        if (result != ESP_OK) return result;
        std::string verified;
        bool found = false;
        result = ReadSlotAt(slot_address, kSlotMagic, transaction.profile, verified, found);
        if (result != ESP_OK || found) return result == ESP_OK ? ESP_ERR_INVALID_CRC : result;
    }
    return ClearTransaction();
}

esp_err_t RecoverLocked() {
    TransactionRecord transaction{};
    bool found = false;
    esp_err_t result = ReadTransaction(transaction, found);
    if (result == ESP_ERR_INVALID_CRC) {
        // A torn metadata write cannot have modified the profile slot because
        // the slot is touched only after a complete, CRC-valid PREPARED record.
        return ESP_OK;
    }
    if (result != ESP_OK || !found) return result;

    bool committed = false;
    result = ReadCommit(transaction, committed);
    if (result != ESP_OK) return result;
    if (committed) {
        std::string current;
        bool current_found = false;
        result = ReadSlotAt(kSlotAddresses[transaction.profile], kSlotMagic,
                            transaction.profile, current, current_found);
        if (result != ESP_OK && result != ESP_ERR_INVALID_CRC) return result;
        if (result == ESP_OK && current_found &&
            current.size() == transaction.new_length &&
            Crc32(current.data(), current.size()) == transaction.new_crc) {
            return ESP_OK;
        }
    }
    return RestoreTransaction(transaction);
}
} // namespace

esp_err_t PromptStore::Read(const char* profile, std::string& value, bool& found) {
    const int index = ProfileIndex(profile);
    if (index < 0) return ESP_ERR_INVALID_ARG;

    std::lock_guard<std::mutex> lock(g_store_mutex);
    esp_err_t result = EnsureLayout();
    if (result != ESP_OK) return result;
    result = RecoverLocked();
    if (result != ESP_OK) return result;
    return ReadSlotAt(kSlotAddresses[index], kSlotMagic,
                      static_cast<uint8_t>(index), value, found);
}

esp_err_t PromptStore::Save(const char* profile,
                            const std::string& value,
                            const std::string& previous_value,
                            bool previous_exists) {
    const int index = ProfileIndex(profile);
    if (index < 0) return ESP_ERR_INVALID_ARG;
    if (value.size() > kMaxPromptBytes ||
        value.find('\0') != std::string::npos ||
        previous_value.size() > kMaxPromptBytes ||
        previous_value.find('\0') != std::string::npos) {
        return ESP_ERR_INVALID_SIZE;
    }

    std::lock_guard<std::mutex> lock(g_store_mutex);
    esp_err_t result = EnsureLayout();
    if (result != ESP_OK) return result;
    result = RecoverLocked();
    if (result != ESP_OK) return result;

    std::string old_value;
    bool old_valid = false;
    bool current_found = false;
    result = ReadSlotAt(kSlotAddresses[index], kSlotMagic,
                        static_cast<uint8_t>(index), old_value, current_found);
    if (result == ESP_OK && current_found) {
        old_valid = true;
    } else if (result == ESP_OK && previous_exists) {
        old_value = previous_value;
        old_valid = true;
    } else if (result == ESP_ERR_INVALID_CRC) {
        // A corrupt slot has no trustworthy current value. Use the legacy
        // fallback as the rollback copy when available; otherwise recover to
        // an empty slot so the explicitly submitted replacement can proceed.
        if (previous_exists) {
            old_value = previous_value;
            old_valid = true;
        }
    } else if (result != ESP_OK) {
        return result;
    }

    // The previous profile is already intact when metadata is cleared. The
    // journal is verified before PREPARED is written, so a torn journal write
    // never causes recovery to overwrite the only good profile copy.
    result = EraseRange(kMetadataAddress, kSectorSize);
    if (result != ESP_OK) return result;
    result = EraseRange(kJournalAddress, kSlotSize);
    if (result != ESP_OK) return result;

    const std::string journal_value = old_valid ? old_value : std::string();
    result = WriteSlotAt(kJournalAddress, kJournalMagic,
                         static_cast<uint8_t>(index), journal_value);
    if (result != ESP_OK) return result;

    std::string journal_verified;
    bool journal_found = false;
    result = ReadSlotAt(kJournalAddress, kJournalMagic,
                        static_cast<uint8_t>(index), journal_verified, journal_found);
    if (result != ESP_OK || !journal_found || journal_verified != journal_value) {
        return result == ESP_OK ? ESP_ERR_INVALID_CRC : result;
    }

    const TransactionRecord transaction =
        MakeTransaction(static_cast<uint8_t>(index), old_valid, old_value, value);
    result = WriteFlash(kMetadataAddress, &transaction, sizeof(transaction));
    if (result != ESP_OK) return result;

    // Never erase the live profile until the PREPARED record is readable and
    // CRC-valid. This closes the recovery gap if a flash write is incomplete.
    TransactionRecord prepared_check{};
    bool prepared_found = false;
    result = ReadTransaction(prepared_check, prepared_found);
    if (result != ESP_OK || !prepared_found ||
        prepared_check.record_crc != transaction.record_crc) {
        return result == ESP_OK ? ESP_ERR_INVALID_CRC : result;
    }

    result = WriteSlotAt(kSlotAddresses[index], kSlotMagic,
                         static_cast<uint8_t>(index), value);
    if (result != ESP_OK) {
        const esp_err_t recovery = RestoreTransaction(transaction);
        return recovery == ESP_OK ? result : recovery;
    }

    std::string verified;
    bool verified_found = false;
    result = ReadSlotAt(kSlotAddresses[index], kSlotMagic,
                        static_cast<uint8_t>(index), verified, verified_found);
    if (result != ESP_OK || !verified_found || verified != value) {
        const esp_err_t recovery = RestoreTransaction(transaction);
        return recovery == ESP_OK
            ? (result == ESP_OK ? ESP_ERR_INVALID_CRC : result)
            : recovery;
    }

    const CommitRecord commit = MakeCommit(transaction);
    result = WriteFlash(kMetadataAddress + 64, &commit, sizeof(commit));
    if (result != ESP_OK) {
        const esp_err_t recovery = RestoreTransaction(transaction);
        return recovery == ESP_OK ? result : recovery;
    }

    bool committed = false;
    result = ReadCommit(transaction, committed);
    if (result != ESP_OK || !committed) {
        const esp_err_t recovery = RestoreTransaction(transaction);
        return recovery == ESP_OK
            ? (result == ESP_OK ? ESP_ERR_INVALID_CRC : result)
            : recovery;
    }
    return ESP_OK;
}
