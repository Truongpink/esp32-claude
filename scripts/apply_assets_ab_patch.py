#!/usr/bin/env python3
"""Apply ChatAI TPIOS MultiNet6 and logical A/B Assets patches to pinned XiaoZhi."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
UPSTREAM = ROOT / "xiaozhi-src"


def replace_once(path: Path, old: str, new: str) -> None:
    text = path.read_text(encoding="utf-8")
    if new in text:
        return
    count = text.count(old)
    if count != 1:
        raise SystemExit(f"Expected exactly one patch anchor in {path}: found {count}: {old[:100]!r}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")


if not (UPSTREAM / "main" / "assets.cc").is_file():
    raise SystemExit("Pinned XiaoZhi source is missing; refusing to patch.")

# Keep the physical 8 MiB assets partition and split it into two logical 4 MiB slots.
assets_h = UPSTREAM / "main" / "assets.h"
replace_once(
    assets_h,
    "    const esp_partition_t* partition_ = nullptr;\n",
    "    esp_partition_t partition_view_{};\n"
    "    const esp_partition_t* partition_ = nullptr;\n",
)

assets_cc = UPSTREAM / "main" / "assets.cc"
replace_once(assets_cc, "#include <cstring>\n", "#include <cstring>\n#include <algorithm>\n#include <vector>\n#include <nvs.h>\n")
old_find = """bool Assets::FindPartition(Assets* assets) {
    assets->partition_ = esp_partition_find_first(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY,
                                                  PARTITION_LABEL);
    if (assets->partition_ == nullptr) {
        ESP_LOGI(TAG, "No assets partition found");
        return false;
    }
    return true;
}"""
new_find = """namespace {
constexpr size_t kChatAiAssetsSlotSize = 4 * 1024 * 1024;

uint8_t ReadChatAiActiveAssetsSlot() {
    nvs_handle_t handle{};
    uint8_t slot = 0;
    if (nvs_open("assets_ab", NVS_READONLY, &handle) == ESP_OK) {
        (void)nvs_get_u8(handle, "active", &slot);
        nvs_close(handle);
    }
    return slot < 2 ? slot : 0;
}

bool ValidateChatAiAssetsSlot(const esp_partition_t* base, uint8_t slot) {
    if (base == nullptr || slot > 1 || base->size < 2 * kChatAiAssetsSlotSize) return false;
    const size_t offset = static_cast<size_t>(slot) * kChatAiAssetsSlotSize;
    uint32_t header[3]{};
    if (esp_partition_read(base, offset, header, sizeof(header)) != ESP_OK) return false;
    const uint32_t file_count = header[0];
    const uint32_t expected_checksum = header[1] & 0xFFFF;
    const uint32_t payload_size = header[2];
    if (file_count == 0 || file_count > 256 ||
        payload_size == 0 || payload_size > kChatAiAssetsSlotSize - sizeof(header) ||
        static_cast<uint64_t>(file_count) * 44 > payload_size) return false;

    // Keep this boot-time validation frame below ESP-IDF's 1536-byte stack limit.
    uint8_t buffer[1024];
    uint32_t checksum = 0;
    size_t consumed = 0;
    while (consumed < payload_size) {
        const size_t count = std::min<size_t>(sizeof(buffer), static_cast<size_t>(payload_size) - consumed);
        if (esp_partition_read(base, offset + sizeof(header) + consumed, buffer, count) != ESP_OK) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) checksum = (checksum + buffer[i]) & 0xFFFF;
        consumed += count;
    }
    return checksum == expected_checksum;
}
}  // namespace

bool Assets::FindPartition(Assets* assets) {
    const esp_partition_t* base = esp_partition_find_first(
        ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, PARTITION_LABEL);
    if (base == nullptr) {
        ESP_LOGI(TAG, "No assets partition found");
        return false;
    }

    if (base->size >= 2 * kChatAiAssetsSlotSize) {
        const uint8_t active = ReadChatAiActiveAssetsSlot();
        const uint8_t candidates[] = {active, static_cast<uint8_t>(1 - active)};
        for (uint8_t slot : candidates) {
            if (!ValidateChatAiAssetsSlot(base, slot)) continue;
            assets->partition_view_ = *base;
            assets->partition_view_.address = base->address + slot * kChatAiAssetsSlotSize;
            assets->partition_view_.size = kChatAiAssetsSlotSize;
            assets->partition_ = &assets->partition_view_;
            if (slot != active) {
                ESP_LOGW(TAG, "Active Assets slot %c failed validation; using intact slot %c",
                         active == 0 ? 'A' : 'B', slot == 0 ? 'A' : 'B');
            } else {
                ESP_LOGI(TAG, "Using ChatAI Assets slot %c", slot == 0 ? 'A' : 'B');
            }
            return true;
        }
        ESP_LOGW(TAG, "No valid 4 MiB A/B Assets slot found; trying legacy full partition");
    }

    assets->partition_view_ = *base;
    assets->partition_ = &assets->partition_view_;
    return true;
}"""
replace_once(assets_cc, old_find, new_find)

# Prevent the upstream downloader from erasing the currently active slot.
replace_once(
    assets_cc,
    '    ESP_LOGI(TAG, "Downloading new version of assets from %s", url.c_str());\n',
    '    (void)url;\n'
    '    (void)progress_callback;\n'
    '    ESP_LOGW(TAG, "Ignoring legacy Assets download URL; keep the mounted A/B slot unchanged.");\n'
    '    return true;\n',
)

# Read the editable Web Admin phrase list from NVS before registering MultiNet commands.
wake_cc = UPSTREAM / "main" / "audio" / "wake_words" / "custom_wake_word.cc"
replace_once(wake_cc, "#include <cJSON.h>\n", "#include <cJSON.h>\n#include <nvs.h>\n")
old_delete = """    cJSON_Delete(root);
}


bool CustomWakeWord::Initialize"""
new_delete = """    cJSON_Delete(root);

    nvs_handle_t settings{};
    if (nvs_open("wake_word", NVS_READONLY, &settings) == ESP_OK) {
        uint8_t globally_enabled = 1;
        (void)nvs_get_u8(settings, "enabled", &globally_enabled);
        bool custom_list_loaded = false;
        size_t phrases_size = 0;
        const esp_err_t size_result = nvs_get_str(settings, "phrases", nullptr, &phrases_size);
        if ((size_result == ESP_OK || size_result == ESP_ERR_NVS_INVALID_LENGTH) && phrases_size > 1 && phrases_size <= 2048) {
            std::vector<char> phrases_json(phrases_size, '\\0');
            if (nvs_get_str(settings, "phrases", phrases_json.data(), &phrases_size) == ESP_OK) {
                cJSON* phrase_list = cJSON_Parse(phrases_json.data());
                if (cJSON_IsArray(phrase_list)) {
                    commands_.clear();
                    custom_list_loaded = true;
                    for (int i = 0; i < cJSON_GetArraySize(phrase_list); ++i) {
                        const cJSON* item = cJSON_GetArrayItem(phrase_list, i);
                        const cJSON* phrase = item ? cJSON_GetObjectItemCaseSensitive(item, "phrase") : nullptr;
                        const cJSON* phrase_enabled = item ? cJSON_GetObjectItemCaseSensitive(item, "enabled") : nullptr;
                        if (cJSON_IsString(phrase) && phrase->valuestring &&
                            (!phrase_enabled || cJSON_IsTrue(phrase_enabled))) {
                            commands_.push_back({phrase->valuestring, phrase->valuestring, "wake"});
                        }
                    }
                }
                if (phrase_list) cJSON_Delete(phrase_list);
            }
        }
        if (globally_enabled == 0) {
            commands_.clear();
        } else if (!custom_list_loaded) {
            // Backward compatibility for devices that still have only the four legacy NVS switches.
            for (auto it = commands_.begin(); it != commands_.end();) {
                const char* key = nullptr;
                if (it->command == "hi lily") key = "hi_lily";
                else if (it->command == "hey lily") key = "hey_lily";
                else if (it->command == "hello lily") key = "hello_lily";
                else if (it->command == "lily") key = "lily";
                uint8_t phrase_enabled = 1;
                if (key != nullptr &&
                    nvs_get_u8(settings, key, &phrase_enabled) == ESP_OK &&
                    phrase_enabled == 0) {
                    it = commands_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        uint8_t sensitivity = 7;
        if (nvs_get_u8(settings, "sensitivity", &sensitivity) != ESP_OK ||
            sensitivity < 1 || sensitivity > 10) {
            sensitivity = 7;
        }
        // Higher UI sensitivity means a lower MultiNet probability threshold.
        threshold_ = 0.50f - static_cast<float>(sensitivity - 1) * 0.05f;
        nvs_close(settings);
    }
}


bool CustomWakeWord::Initialize"""
replace_once(wake_cc, old_delete, new_delete)
replace_once(
    wake_cc,
    "    esp_mn_commands_update();",
    "    if (!commands_.empty()) {\n        esp_mn_commands_update();\n    }",
)
replace_once(
    wake_cc,
    "void CustomWakeWord::Start() {\n    running_ = true;\n}",
    "bool CustomWakeWord::SetDetectionThreshold(float threshold) {\n"
    "    if (threshold < 0.0f || threshold > 0.9999f || multinet_ == nullptr || multinet_model_data_ == nullptr) return false;\n"
    "    std::lock_guard<std::mutex> lock(input_buffer_mutex_);\n"
    "    if (multinet_->set_det_threshold(multinet_model_data_, threshold) != ESP_OK) return false;\n"
    "    threshold_ = threshold;\n"
    "    return true;\n"
    "}\n\n"
    "void CustomWakeWord::Start() {\n    running_ = true;\n}",
)
replace_once(
    wake_cc,
    "void CustomWakeWord::Start() {\n    running_ = true;\n}",
    "void CustomWakeWord::Start() {\n    running_ = !commands_.empty();\n}",
)
replace_once(
    wake_cc,
    "if (multinet_model_data_ == nullptr || data == nullptr || samples == 0) {",
    "if (multinet_model_data_ == nullptr || data == nullptr || samples == 0 || commands_.empty()) {",
)

# Build four independent phrase records from the pipe-delimited sdkconfig string.
builder = UPSTREAM / "scripts" / "build_default_assets.py"
old_commands = """            "commands": [
                {
                    "command": custom_wake_word_config['wake_word'],
                    "text": custom_wake_word_config['display'],
                    "action": "wake"
                }
            ]"""
new_commands = """            "commands": [
                {
                    "command": phrase.strip(),
                    "text": custom_wake_word_config['display'],
                    "action": "wake"
                }
                for phrase in custom_wake_word_config['wake_word'].split("|")
                if phrase.strip()
            ]"""
replace_once(builder, old_commands, new_commands)
old_models = """    if wake_word_config['use_custom_wake_word']:
        multinet_model_paths = get_multinet_model_paths(multinet_model_names, args.esp_sr_model_path)
    elif multinet_model_names:"""
new_models = """    if wake_word_config['use_custom_wake_word']:
        multinet_model_paths = get_multinet_model_paths(multinet_model_names, args.esp_sr_model_path)
        if len(multinet_model_paths) != len(multinet_model_names):
            parser.error("Selected ESP-SR MultiNet model files are missing; refusing to build Assets without the requested model")
    elif multinet_model_names:"""
replace_once(builder, old_models, new_models)

# Limit generated assets to one 4 MiB logical slot, not the full 8 MiB partition.
cmake = UPSTREAM / "main" / "CMakeLists.txt"
replace_once(
    cmake,
    '    partition_table_get_partition_info(assets_partition_size "--partition-name assets" "size")\n'
    '    if(assets_partition_size)\n',
    '    if(CONFIG_BOARD_TYPE_CHAT_AI_TPIOS)\n'
    '        set(assets_partition_size "0x400000")\n'
    '    else()\n'
    '        partition_table_get_partition_info(assets_partition_size "--partition-name assets" "size")\n'
    '    endif()\n'
    '    if(assets_partition_size)\n',
)
replace_once(
    cmake,
    '    partition_table_get_partition_info(assets_limit "--partition-name assets" "size")\n'
    '    if(assets_limit)\n',
    '    if(CONFIG_BOARD_TYPE_CHAT_AI_TPIOS)\n'
    '        set(assets_limit "0x400000")\n'
    '    else()\n'
    '        partition_table_get_partition_info(assets_limit "--partition-name assets" "size")\n'
    '    endif()\n'
    '    if(assets_limit)\n',
)

# No physical partition-table edit: A is the existing image at offset zero.
sdkconfig = UPSTREAM / "sdkconfig.defaults"
defaults = (
    "\n# ChatAI TPIOS: ESP-SR 2.4.7 English MultiNet6 + Lily wake phrases\n"
    "CONFIG_USE_CUSTOM_WAKE_WORD=y\n"
    "CONFIG_SR_MN_EN_MULTINET6_QUANT=y\n"
    'CONFIG_CUSTOM_WAKE_WORD="hi lily|hey lily|hello lily|lily"\n'
    'CONFIG_CUSTOM_WAKE_WORD_DISPLAY="Lily"\n'
    "CONFIG_CUSTOM_WAKE_WORD_THRESHOLD=20\n"
    "CONFIG_SEND_WAKE_WORD_DATA=n\n"
    "CONFIG_FLASH_DEFAULT_ASSETS=y\n"
)
current = sdkconfig.read_text(encoding="utf-8")
if "CONFIG_SR_MN_EN_MULTINET6_QUANT=y" not in current:
    sdkconfig.write_text(current.rstrip() + defaults, encoding="utf-8")

# Expose the ESP-SR MultiNet detection threshold as a real runtime control.
wake_h = UPSTREAM / "main" / "audio" / "wake_words" / "custom_wake_word.h"
replace_once(
    wake_h,
    "    void Start();\n",
    "    bool SetDetectionThreshold(float threshold);\n    void Start();\n",
)
audio_engine_h = UPSTREAM / "main" / "audio" / "audio_engine.h"
replace_once(
    audio_engine_h,
    "    virtual size_t GetFeedSize() const = 0;\n",
    "    virtual size_t GetFeedSize() const = 0;\n"
    "    virtual bool SetWakeWordThreshold(float threshold) { (void)threshold; return false; }\n",
)
afe_h = UPSTREAM / "main" / "audio" / "engines" / "afe_audio_engine.h"
replace_once(
    afe_h,
    "    size_t GetFeedSize() const override;\n",
    "    size_t GetFeedSize() const override;\n"
    "    bool SetWakeWordThreshold(float threshold) override;\n",
)
afe_cc = UPSTREAM / "main" / "audio" / "engines" / "afe_audio_engine.cc"
replace_once(
    afe_cc,
    "std::vector<std::string> AfeAudioEngine::GetWakeWords() const {",
    "bool AfeAudioEngine::SetWakeWordThreshold(float threshold) {\n"
    "    return custom_wake_word_ && custom_wake_word_->SetDetectionThreshold(threshold);\n"
    "}\n\n"
    "std::vector<std::string> AfeAudioEngine::GetWakeWords() const {",
)
audio_service_h = UPSTREAM / "main" / "audio" / "audio_service.h"
replace_once(
    audio_service_h,
    "    std::vector<std::string> GetWakeWords() const;\n",
    "    std::vector<std::string> GetWakeWords() const;\n"
    "    bool SetWakeWordThreshold(float threshold);\n",
)
audio_service_cc = UPSTREAM / "main" / "audio" / "audio_service.cc"
replace_once(
    audio_service_cc,
    "std::vector<std::string> AudioService::GetWakeWords() const {\n"
    "    return audio_engine_initialized_ ? audio_engine_->GetWakeWords() : std::vector<std::string>{};\n"
    "}\n",
    "std::vector<std::string> AudioService::GetWakeWords() const {\n"
    "    return audio_engine_initialized_ ? audio_engine_->GetWakeWords() : std::vector<std::string>{};\n"
    "}\n\n"
    "bool AudioService::SetWakeWordThreshold(float threshold) {\n"
    "    return audio_engine_initialized_ && audio_engine_ && audio_engine_->SetWakeWordThreshold(threshold);\n"
    "}\n",
)

print("Applied ChatAI TPIOS logical A/B Assets and ESP-SR MultiNet6 patches.")
