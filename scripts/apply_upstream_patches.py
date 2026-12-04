#!/usr/bin/env python3
"""Apply the ChatAI TPIOS board overlay to the pinned XiaoZhi source tree."""
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[1]
UPSTREAM = ROOT / "xiaozhi-src"
BOARD_SRC = ROOT / "firmware" / "board" / "chatai-tpios"
BOARD_DST = UPSTREAM / "main" / "boards" / "chatai-tpios"

def replace_once(path: Path, old: str, new: str) -> None:
    text = path.read_text(encoding="utf-8")
    if new in text:
        return
    count = text.count(old)
    if count != 1:
        raise SystemExit(f"Expected exactly one patch anchor in {path}: {old!r}; found {count}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")

if not (UPSTREAM / "CMakeLists.txt").is_file():
    raise SystemExit("Pinned upstream source not found at ./xiaozhi-src")

shutil.copytree(BOARD_SRC, BOARD_DST, dirs_exist_ok=True)
PROTOCOL_SRC = ROOT / "firmware" / "protocols"
PROTOCOL_DST = UPSTREAM / "main" / "protocols"
shutil.copytree(PROTOCOL_SRC, PROTOCOL_DST, dirs_exist_ok=True)

# Brand the first-boot provisioning network and keep OTA out of the basic release UI.
wifi_board = UPSTREAM / "main" / "boards" / "common" / "wifi_board.cc"
replace_once(
    wifi_board,
    'config.ssid_prefix = "Xiaozhi";',
    'config.ssid_prefix = "ChatAI-TPIOS";',
)

# Preserve all user configuration when NVS reports an initialization problem.
# Never erase NVS automatically at boot: stop startup safely and keep the
# stored Gemini, Wi-Fi, Project, and Web Admin settings untouched.
replace_once(
    UPSTREAM / "main" / "main.cc",
    '    // Initialize NVS flash for WiFi configuration\n'
    '    esp_err_t ret = nvs_flash_init();\n'
    '    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {\n'
    '        ESP_LOGW(TAG, "Erasing NVS flash to fix corruption");\n'
    '        ESP_ERROR_CHECK(nvs_flash_erase());\n'
    '        ret = nvs_flash_init();\n'
    '    }\n'
    '    ESP_ERROR_CHECK(ret);\n',
    '    // Initialize NVS without ever erasing user data automatically.\n'
    '    esp_err_t ret = nvs_flash_init();\n'
    '    if (ret != ESP_OK) {\n'
    '        ESP_LOGE(TAG, "NVS initialization failed (%s). Automatic erase is disabled; preserving stored configuration. Application startup is stopped.", esp_err_to_name(ret));\n'
    '        // NVS-backed services must not start with an invalid/unavailable store.\n'
    '        // Block this task without rebooting or modifying the NVS partition.\n'
    '        while (true) {\n'
    '            vTaskDelay(pdMS_TO_TICKS(1000));\n'
    '        }\n'
    '    }\n',
)
# Emit read-only NVS capacity statistics immediately after successful NVS initialization.
# nvs_get_stats() inspects the initialized default NVS partition. It does not
# open a writable handle, create keys, commit data, erase pages, or alter partitions.
replace_once(
    UPSTREAM / "main" / "main.cc",
    '    // Initialize and run the application\n',
    '    // Read-only ECC Shin NVS capacity diagnostic.\n'
    '    nvs_stats_t nvs_stats{};\n'
    '    const esp_err_t nvs_stats_result = nvs_get_stats(nullptr, &nvs_stats);\n'
    '    if (nvs_stats_result == ESP_OK) {\n'
    '        ESP_LOGI(TAG, "ECC_NVS_DIAGNOSTIC partition=nvs total_entries=%u used_entries=%u free_entries=%u namespace_count=%u write_test=NOT_PERFORMED erase_test=NOT_PERFORMED",\n'
    '                 static_cast<unsigned>(nvs_stats.total_entries),\n'
    '                 static_cast<unsigned>(nvs_stats.used_entries),\n'
    '                 static_cast<unsigned>(nvs_stats.free_entries),\n'
    '                 static_cast<unsigned>(nvs_stats.namespace_count));\n'
    '    } else {\n'
    '        ESP_LOGE(TAG, "ECC_NVS_DIAGNOSTIC partition=nvs stats_error=%s write_test=NOT_PERFORMED erase_test=NOT_PERFORMED",\n'
    '                 esp_err_to_name(nvs_stats_result));\n'
    '    }\n'
    '\n'
    '    // Initialize and run the application\n',
)

replace_once(
    wifi_board,
    "config.show_ota_config = true;",
    "config.show_ota_config = false;",
)

# Keep station mode alive when saved credentials are temporarily unavailable.
# WifiStation already retries and scans saved networks with exponential backoff.
# A boot-time timeout must not stop that retry loop or replace it with config AP.
replace_once(
    wifi_board,
    'void WifiBoard::OnWifiConnectTimeout(void* arg) {\n'
    '    auto* board = static_cast<WifiBoard*>(arg);\n'
    '    ESP_LOGW(TAG, "WiFi connection timeout, entering config mode");\n'
    '\n'
    '    WifiManager::GetInstance().StopStation();\n'
    '    board->StartWifiConfigMode();\n'
    '}',
    'void WifiBoard::OnWifiConnectTimeout(void* arg) {\n'
    '    (void)arg;\n'
    '    ESP_LOGW(TAG, "Initial WiFi connection is taking longer than %d seconds; keeping station active for automatic retries", CONNECT_TIMEOUT_SEC);\n'
    '}',
)

kconfig = UPSTREAM / "main" / "Kconfig.projbuild"
replace_once(
    kconfig,
    "    default BOARD_TYPE_BREAD_COMPACT_WIFI if IDF_TARGET_ESP32S3",
    "    default BOARD_TYPE_CHAT_AI_TPIOS if IDF_TARGET_ESP32S3",
)
replace_once(
    kconfig,
    "    config BOARD_TYPE_BREAD_COMPACT_WIFI\n",
    '    config BOARD_TYPE_CHAT_AI_TPIOS\n'
    '        bool "ChatAI TPIOS (ESP32-S3, SSD1306 128x64)"\n'
    '        depends on IDF_TARGET_ESP32S3\n'
    '    config BOARD_TYPE_BREAD_COMPACT_WIFI\n',
)

# Make the upstream OLED type choice available to this board and select its
# verified 128x64 SSD1306 panel by default.
replace_once(
    kconfig,
    '    depends on BOARD_TYPE_BREAD_COMPACT_WIFI || BOARD_TYPE_BREAD_COMPACT_ML307 || BOARD_TYPE_BREAD_COMPACT_NT26 || BOARD_TYPE_BREAD_COMPACT_ESP32 || BOARD_TYPE_HU_087 || (BOARD_TYPE_WK_ESP32S3_DEV && WK_ESP32S3_DEV_DISPLAY_OLED)\n',
    '    depends on BOARD_TYPE_CHAT_AI_TPIOS || BOARD_TYPE_BREAD_COMPACT_WIFI || BOARD_TYPE_BREAD_COMPACT_ML307 || BOARD_TYPE_BREAD_COMPACT_NT26 || BOARD_TYPE_BREAD_COMPACT_ESP32 || BOARD_TYPE_HU_087 || (BOARD_TYPE_WK_ESP32S3_DEV && WK_ESP32S3_DEV_DISPLAY_OLED)\n',
)
replace_once(
    kconfig,
    '    default OLED_SSD1306_128X32\n',
    '    default OLED_SSD1306_128X64 if BOARD_TYPE_CHAT_AI_TPIOS\n'
    '    default OLED_SSD1306_128X32\n',
)

cmake = UPSTREAM / "main" / "CMakeLists.txt"
# ESP-IDF 6.x ships mDNS as a managed component rather than a built-in one.
# Declare it in the upstream main component manifest before requiring it in CMake.
manifest = UPSTREAM / "main" / "idf_component.yml"
replace_once(
    manifest,
    "dependencies:\n",
    "dependencies:\n"
    "  espressif/mdns: ^1.15.1\n",
)

replace_once(
    cmake,
    'set(MAIN_PRIV_REQUIRES_EXTRA "")\n',
    'set(MAIN_PRIV_REQUIRES_EXTRA "")\n'
    'set(MAIN_EMBED_TXTFILES "")\n'
    'if(CONFIG_BOARD_TYPE_CHAT_AI_TPIOS)\n'
    '    list(APPEND MAIN_EMBED_TXTFILES "boards/chatai-tpios/web_admin.html")\n'
    'endif()\n'
    'list(APPEND MAIN_PRIV_REQUIRES_EXTRA esp_http_server esp_http_client mdns efuse esp_partition)\n',
)
replace_once(
    cmake,
    'set(INCLUDE_DIRS "." "display" "display/lvgl_display" "display/lvgl_display/jpg" "audio" "audio/demuxer" "protocols")\n',
    'set(INCLUDE_DIRS "." "display" "display/lvgl_display" "display/lvgl_display/jpg" "audio" "audio/demuxer" "protocols")\n'
    'if(CONFIG_BOARD_TYPE_CHAT_AI_TPIOS)\n'
    '    list(APPEND INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/boards/chatai-tpios")\n'
    'endif()\n',
)
replace_once(
    cmake,
    '                    EMBED_FILES ${LANG_SOUNDS} ${COMMON_SOUNDS}\n',
    '                    EMBED_FILES ${LANG_SOUNDS} ${COMMON_SOUNDS}\n'
    '                    EMBED_TXTFILES ${MAIN_EMBED_TXTFILES}\n',
)
replace_once(
    cmake,
    '                        PRIVATE TEXT_FONT_SIZE=${TEXT_FONT_SIZE} TEXT_FONT_BPP=${TEXT_FONT_BPP}\n',
    '                        PRIVATE TEXT_FONT_SIZE=${TEXT_FONT_SIZE} TEXT_FONT_BPP=${TEXT_FONT_BPP}\n'
    '                        PRIVATE CHATAI_FIRMWARE_VERSION=\\"${CHATAI_FIRMWARE_VERSION}\\"\n',
)

replace_once(
    cmake,
    "if(CONFIG_BOARD_TYPE_BREAD_COMPACT_WIFI)\n",
    'if(CONFIG_BOARD_TYPE_CHAT_AI_TPIOS)\n'
    '    set(BOARD_DIR "chatai-tpios")\n'
    '    set(BUILTIN_TEXT_FONT font_noto_sans_basic_14_1)\n'
    '    set(BUILTIN_ICON_FONT font_material_symbols_14_1)\n'
    'elseif(CONFIG_BOARD_TYPE_BREAD_COMPACT_WIFI)\n',
)


# Add the dedicated Gemini Live transport to the upstream component build.
replace_once(
    cmake,
    '            "protocols/websocket_protocol.cc"\n',
    '            "protocols/websocket_protocol.cc"\n'
    '            "protocols/gemini_live_protocol.cc"\n',
)

replace_once(
    UPSTREAM / "main" / "application.cc",
    '#include "websocket_protocol.h"\n',
    '#include "websocket_protocol.h"\n'
    '#include "gemini_live_protocol.h"\n'
    '#include <esp_ota_ops.h>\n',
)
replace_once(
    UPSTREAM / "main" / "application.cc",
    '    if (ota_->HasMqttConfig()) {\n'
    '        protocol_ = std::make_unique<MqttProtocol>();\n'
    '    } else if (ota_->HasWebsocketConfig()) {\n'
    '        protocol_ = std::make_unique<WebsocketProtocol>();\n'
    '    } else {\n'
    '        ESP_LOGW(TAG, "No protocol specified in the OTA config, using MQTT");\n'
    '        protocol_ = std::make_unique<MqttProtocol>();\n'
    '    }\n',
    '    Settings gemini_settings("gemini", false);\n'
    '    if (gemini_settings.GetString("api_key").empty()) {\n'
    '        ESP_LOGW(TAG, "Gemini API key is not configured; use the local Web Admin after Wi-Fi setup");\n'
    '    }\n'
    '    protocol_ = std::make_unique<GeminiLiveProtocol>(audio_service_);\n',
)


# Keep the basic firmware independent from XiaoZhi cloud version/assets services.
replace_once(
    UPSTREAM / "main" / "application.cc",
    '    // Create OTA object for activation process\n'
    '    ota_ = std::make_unique<Ota>();\n'
    '\n'
    '    // Check for new assets version\n'
    '    CheckAssetsVersion();\n'
    '\n'
    '    // Check for new firmware version\n'
    '    CheckNewVersion();\n'
    '\n'
    '    // Initialize the protocol\n'
    '    InitializeProtocol();\n',
    '    // Keep the OTA object only for local version/status compatibility.\n'
    '    // Cloud firmware and assets updates are deferred for the basic release.\n'
    '    ota_ = std::make_unique<Ota>();\n'
    '\n'
    '    // Start Gemini Live without contacting XiaoZhi cloud services.\n'
    '    InitializeProtocol();\n',
)

# Confirm an OTA image only after the application activation path has completed.
replace_once(
    UPSTREAM / "main" / "application.cc",
    'void Application::HandleActivationDoneEvent() {\n    ESP_LOGI(TAG, "Activation done");\n',
    'void Application::HandleActivationDoneEvent() {\n'
    '    // Confirm OTA only after the application has completed its activation path.\n'
    '    // This preserves rollback protection during early startup, but prevents a\n'
    '    // later reset from reverting firmware that reached its usable state.\n'
    '    const esp_partition_t* running_partition = esp_ota_get_running_partition();\n'
    '    esp_ota_img_states_t ota_state;\n'
    '    if (running_partition != nullptr &&\n'
    '        esp_ota_get_state_partition(running_partition, &ota_state) == ESP_OK &&\n'
    '        ota_state == ESP_OTA_IMG_PENDING_VERIFY) {\n'
    '        const esp_err_t confirm_result = esp_ota_mark_app_valid_cancel_rollback();\n'
    '        if (confirm_result == ESP_OK) {\n'
    '            ESP_LOGI(TAG, "OTA firmware confirmed after application activation");\n'
    '        } else {\n'
    '            ESP_LOGE(TAG, "Failed to confirm OTA firmware: %s", esp_err_to_name(confirm_result));\n'
    '        }\n'
    '    }\n'
    '    ESP_LOGI(TAG, "Activation done");\n',
)

# Show the ChatAI TPIOS wordmark briefly before the ready status.
replace_once(
    UPSTREAM / "main" / "application.cc",
    '    // Setup the display\n'
    '    auto display = board.GetDisplay();\n'
    '    display->SetupUI();\n'
    '    // Print board name/version info\n'
    '    display->SetChatMessage("system", SystemInfo::GetUserAgent().c_str());\n',
    '    // Setup the display\n'
    '    auto display = board.GetDisplay();\n'
    '    display->SetupUI();\n'
    '    display->SetChatMessage("system", "ChatAI TPIOS");\n'
    '    vTaskDelay(pdMS_TO_TICKS(1500));\n'
    '    display->SetChatMessage("system", "");\n'
    '    display->SetStatus("ChatAI sẵn sàng");\n',
)

# Add a bounded raw-PCM bridge for Gemini Live while preserving the default Opus path.
def patch_pcm_audio_bridge() -> None:
    header = UPSTREAM / "main" / "audio" / "audio_service.h"
    source = UPSTREAM / "main" / "audio" / "audio_service.cc"

    # Notify the application event loop when raw PCM is ready for transport.
    replace_once(
        header,
        "    std::function<void(void)> on_send_queue_available;\n",
        "    std::function<void(void)> on_send_queue_available;\n"
        "    std::function<void(void)> on_pcm_input_available;\n",
    )
    replace_once(
        header,
        "    std::unique_ptr<AudioStreamPacket> PopPacketFromSendQueue();\n",
        "    std::unique_ptr<AudioStreamPacket> PopPacketFromSendQueue();\n"
        "    // Optional raw PCM bridge for non-Opus transports (Gemini Live).\n"
        "    // Disabled by default; the existing XiaoZhi Opus path remains unchanged.\n"
        "    void EnablePcmBridge(bool enable);\n    void EnablePcmPlaybackMode(bool enable);\n"
        "    bool PopPcmInput(std::vector<int16_t>& pcm);\n"
        "    bool PushPcmPlayback(std::vector<int16_t>&& pcm);\n"
        "    void ClearPcmPlayback();\n",
    )
    replace_once(
        header,
        "    FixedQueue<AudioTask, MAX_PLAYBACK_TASKS_IN_QUEUE> audio_playback_queue_;\n",
        "    FixedQueue<AudioTask, 24> audio_playback_queue_;\n"
        "    // 24 PCM slots buffer up to 1.44 s of 24 kHz output without dropping older speech.\n"
        "    // Four 60 ms mono PCM capture frames keep microphone latency bounded.\n"
        "    FixedQueue<std::vector<int16_t>, 4> pcm_input_queue_;\n"
        "    std::atomic<bool> pcm_bridge_enabled_{false};\n"
        "    std::atomic<bool> pcm_playback_mode_{false};\n",
    )
    replace_once(
        source,
        "    audio_engine_->OnOutput([this](std::vector<int16_t>&& data) {\n"
        "        PushTaskToEncodeQueue(kAudioTaskTypeEncodeToSendQueue, std::move(data));\n"
        "    });",
        "    audio_engine_->OnOutput([this](std::vector<int16_t>&& data) {\n"
        "        if (pcm_bridge_enabled_.load()) {\n"
        "            std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "            if (pcm_input_queue_.full()) {\n"
        "                pcm_input_queue_.pop_front();  // Drop oldest real-time capture frame.\n"
        "            }\n"
        "            pcm_input_queue_.push_back(std::move(data));\n"
        "            audio_queue_cv_.notify_all();\n"
        "            if (callbacks_.on_pcm_input_available) {\n"
        "                callbacks_.on_pcm_input_available();\n"
        "            }\n"
        "            return;\n"
        "        }\n"
        "        PushTaskToEncodeQueue(kAudioTaskTypeEncodeToSendQueue, std::move(data));\n"
        "    });",
    )
    replace_once(
        source,
        "void AudioService::EncodeWakeWord() {",
        "void AudioService::EnablePcmPlaybackMode(bool enable) {\n"
        "    pcm_playback_mode_.store(enable);\n"
        "}\n"
        "\nvoid AudioService::EnablePcmBridge(bool enable) {\n"
        "    pcm_bridge_enabled_.store(enable);\n"
        "    if (!enable) {\n"
        "        std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "        pcm_input_queue_.clear();\n"
        "    }\n"
        "}\n"
        "\nbool AudioService::PopPcmInput(std::vector<int16_t>& pcm) {\n"
        "    std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "    if (pcm_input_queue_.empty()) {\n"
        "        return false;\n"
        "    }\n"
        "    pcm = std::move(pcm_input_queue_.front());\n"
        "    pcm_input_queue_.pop_front();\n"
        "    return true;\n"
        "}\n"
        "\nbool AudioService::PushPcmPlayback(std::vector<int16_t>&& pcm) {\n"
        "    if (pcm.empty() || service_stopped_.load()) {\n"
        "        return false;\n"
        "    }\n"
        "    std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "    if (audio_playback_queue_.full()) {\n"
        "        return false;  // Never silently discard already queued speech.\n"
        "    }\n"
        "    AudioTask task;\n"
        "    task.type = kAudioTaskTypeDecodeToPlaybackQueue;\n"
        "    task.pcm = std::move(pcm);\n"
        "    if (!audio_playback_queue_.push_back(std::move(task))) {\n"
        "        return false;\n"
        "    }\n"
        "    playback_drained_notified_ = false;\n"
        "    audio_queue_cv_.notify_all();\n"
        "    return true;\n"
        "}\n"
        "\nvoid AudioService::ClearPcmPlayback() {\n"
        "    bool notify_drained = false;\n"
        "    {\n"
        "        std::lock_guard<std::mutex> lock(audio_queue_mutex_);\n"
        "        audio_playback_queue_.clear();\n"
        "        notify_drained = MarkPlaybackDrainedLocked();\n"
        "        audio_queue_cv_.notify_all();\n"
        "    }\n"
        "    if (notify_drained && callbacks_.on_playback_drained) {\n"
        "        callbacks_.on_playback_drained();\n"
        "    }\n"
        "}\n"
        "\nvoid AudioService::EncodeWakeWord() {",
    )
    replace_once(
        source,
        "        audio_encode_queue_.clear();\n"
        "        audio_decode_queue_.clear();",
        "        pcm_bridge_enabled_.store(false);\n"
        "        pcm_playback_mode_.store(false);\n"
        "        audio_encode_queue_.clear();\n"
        "        pcm_input_queue_.clear();\n"
        "        audio_decode_queue_.clear();",
    )

    # Keep raw PCM speaker data when the application resets the Opus decoder on TTS start.
    replace_once(
        source,
        "        timestamp_queue_.clear();\n"
        "        audio_decode_queue_.clear();\n"
        "        audio_playback_queue_.clear();\n"
        "        audio_testing_queue_.clear();\n",
        "        timestamp_queue_.clear();\n"
        "        audio_decode_queue_.clear();\n"
        "        if (!pcm_playback_mode_.load()) {\n"
        "            audio_playback_queue_.clear();\n"
        "        }\n"
        "        audio_testing_queue_.clear();\n",
    )

patch_pcm_audio_bridge()

# Route PCM-ready notifications through the existing Application event loop.
def patch_pcm_application_event() -> None:
    application = UPSTREAM / "main" / "application.cc"
    replace_once(
        application,
        "    callbacks.on_send_queue_available = [this]() {\n"
        "        xEventGroupSetBits(event_group_, MAIN_EVENT_SEND_AUDIO);\n"
        "    };\n",
        "    callbacks.on_send_queue_available = [this]() {\n"
        "        xEventGroupSetBits(event_group_, MAIN_EVENT_SEND_AUDIO);\n"
        "    };\n"
        "    callbacks.on_pcm_input_available = [this]() {\n"
        "        xEventGroupSetBits(event_group_, MAIN_EVENT_PROTOCOL_PENDING);\n"
        "    };\n",
    )


patch_pcm_application_event()

from apply_pcm_playback_ring_patch import apply_pcm_playback_ring
apply_pcm_playback_ring(UPSTREAM)

# Persist microphone gain and apply it to the standard I2S capture path.
# Sensitivity is 1-10: level 5 is unity; lower levels attenuate and higher levels amplify.
def patch_audio_input_gain() -> None:
    audio_codec = UPSTREAM / "main" / "audio" / "audio_codec.cc"
    audio_header = UPSTREAM / "main" / "audio" / "audio_codec.h"
    no_audio_codec = UPSTREAM / "main" / "audio" / "codecs" / "no_audio_codec.cc"

    replace_once(
        audio_header,
        "    float input_gain_ = 0.0;\n",
        "    float input_gain_ = 5.0;\n",
    )
    replace_once(
        audio_codec,
        '    if (output_volume_ <= 0) {\n'
        '        ESP_LOGW(TAG, "Output volume value (%d) is too small, setting to default (10)", output_volume_);\n'
        '        output_volume_ = 10;\n'
        '    }\n\n'
        '    ESP_LOGI(TAG, "Audio codec started");\n',
        '    if (output_volume_ < 0) {\n'
        '        ESP_LOGW(TAG, "Output volume value (%d) is too small, setting to default (10)", output_volume_);\n'
        '        output_volume_ = 10;\n'
        '    }\n'
        '    input_gain_ = static_cast<float>(settings.GetInt("input_gain", 5));\n'
        '    if (input_gain_ < 1.0f) input_gain_ = 1.0f;\n'
        '    if (input_gain_ > 10.0f) input_gain_ = 10.0f;\n\n'
        '    ESP_LOGI(TAG, "Audio codec started");\n',
    )
    replace_once(
        audio_codec,
        'void AudioCodec::SetInputGain(float gain) {\n'
        '    input_gain_ = gain;\n'
        '    ESP_LOGI(TAG, "Set input gain to %.1f", input_gain_);\n'
        '}',
        'void AudioCodec::SetInputGain(float gain) {\n'
        '    if (gain < 1.0f) gain = 1.0f;\n'
        '    if (gain > 10.0f) gain = 10.0f;\n'
        '    input_gain_ = static_cast<float>(static_cast<int>(gain + 0.5f));\n'
        '    Settings settings("audio", true);\n'
        '    settings.SetInt("input_gain", static_cast<int>(input_gain_));\n'
        '    ESP_LOGI(TAG, "Set input gain to %.1f", input_gain_);\n'
        '}',
    )
    replace_once(
        no_audio_codec,
        "    if (input_gain_ > 0) {\n        int gain_factor = (int)input_gain_;\n        for (int i = 0; i < samples; i++) {\n            int32_t amplified = dest[i] * gain_factor;\n            dest[i] = (amplified > INT16_MAX) ? INT16_MAX : (amplified < -INT16_MAX) ? -INT16_MAX : (int16_t)amplified;\n        }\n    }\n",
        "    const float gain_factor = input_gain_ / 5.0f;\n    if (gain_factor != 1.0f) {\n        for (int i = 0; i < samples; i++) {\n            const int32_t amplified = static_cast<int32_t>(static_cast<float>(dest[i]) * gain_factor);\n            dest[i] = (amplified > INT16_MAX) ? INT16_MAX :\n                      (amplified < -INT16_MAX) ? -INT16_MAX : static_cast<int16_t>(amplified);\n        }\n    }\n",
    )
    replace_once(
        no_audio_codec,
        '        dest[i] = (value > INT16_MAX) ? INT16_MAX : (value < -INT16_MAX) ? -INT16_MAX : (int16_t)value;\n',
        '        dest[i] = (value > INT16_MAX) ? INT16_MAX : (value < -INT16_MAX) ? -INT16_MAX : (int16_t)value;\n'
        '        const int32_t amplified = static_cast<int32_t>(static_cast<float>(dest[i]) * (input_gain_ / 5.0f));\n'
        '        dest[i] = (amplified > INT16_MAX) ? INT16_MAX :\n'
        '                   (amplified < -INT16_MAX) ? -INT16_MAX : static_cast<int16_t>(amplified);\n',
    )


patch_audio_input_gain()

# Enable a bounded NimBLE observer for explicit Web Admin BLE scans.
# Keep the Wi-Fi task on its existing core; pin BT host/controller together on core 1.
bt_defaults = UPSTREAM / "sdkconfig.defaults.esp32s3"
if not bt_defaults.is_file():
    raise SystemExit(f"ESP32-S3 sdkconfig defaults not found: {bt_defaults}")
bt_options = (
    "# ChatAI TPIOS: passive BLE scan with Wi-Fi coexistence\n"
    "CONFIG_BT_ENABLED=y\n"
    "CONFIG_BT_NIMBLE_ENABLED=y\n"
    "CONFIG_BT_CONTROLLER_ENABLED=y\n"
    "CONFIG_BT_NIMBLE_ROLE_OBSERVER=y\n"
    "CONFIG_BT_NIMBLE_HOST_QUEUE_CONG_CHECK=y\n"
    "CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=5120\n"
    "CONFIG_BT_NIMBLE_PINNED_TO_CORE_1=y\n"
    "CONFIG_BT_CTRL_PINNED_TO_CORE_1=y\n"
    "CONFIG_BT_CTRL_BLE_MAX_ACT=1\n"
    "CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y\n"
)
bt_current = bt_defaults.read_text(encoding="utf-8")
if "CONFIG_BT_NIMBLE_ENABLED=y" not in bt_current:
    bt_defaults.write_text(bt_current.rstrip() + "\n\n" + bt_options, encoding="utf-8")


# Add a bounded station-mode Wi-Fi scan that does not feed the station
# manager's reconnect queue. The existing STA event handler normally treats
# every SCAN_DONE event as a reconnect scan; manual Web Admin scans must be
# consumed separately so they cannot switch the active network.
def patch_station_admin_scan() -> None:
    header = UPSTREAM / "managed_components" / "78__esp-wifi-connect" / "include" / "wifi_station.h"
    if not header.is_file():
        candidates = list((UPSTREAM / "managed_components").glob("*/include/wifi_station.h"))
        if len(candidates) != 1:
            raise SystemExit(f"Expected one esp-wifi-connect wifi_station.h; found {len(candidates)}")
        header = candidates[0]
    source = header.parent.parent / "wifi_station.cc"
    if not source.is_file():
        raise SystemExit(f"Expected Wi-Fi station source not found: {source}")

    if "#include <esp_err.h>" not in header.read_text(encoding="utf-8"):
        replace_once(
            header,
            "#include <esp_event.h>\n",
            "#include <esp_event.h>\n#include <esp_err.h>\n",
        )
    replace_once(
        header,
        "    void AddAuth(const std::string &&ssid, const std::string &&password);\n",
        "    void AddAuth(const std::string &&ssid, const std::string &&password);\n"
        "    static esp_err_t ScanAccessPoints(std::vector<wifi_ap_record_t>& records);\n",
    )

    station = source.read_text(encoding="utf-8")
    if "#include <atomic>" not in station:
        replace_once(
            source,
            "#include <cstring>\n",
            "#include <cstring>\n#include <atomic>\n#include <mutex>\n",
        )
    globals_anchor = "#define MAX_RECONNECT_COUNT 5\n"
    globals_added = (
        "#define MAX_RECONNECT_COUNT 5\n"
        "\n"
        "namespace {\n"
        "constexpr EventBits_t kAdminWifiScanDone = BIT3;\n"
        "std::mutex g_admin_wifi_scan_mutex;\n"
        "std::atomic<bool> g_admin_wifi_scan_active{false};\n"
        "EventGroupHandle_t g_admin_wifi_scan_events = nullptr;\n"
        "}\n"
    )
    if "g_admin_wifi_scan_active" not in station:
        replace_once(source, globals_anchor, globals_added)

    event_anchor = (
        "    } else if (event_id == WIFI_EVENT_SCAN_DONE) {\n"
        "        xEventGroupSetBits(this_->event_group_, WIFI_EVENT_SCAN_DONE_BIT);\n"
        "        this_->HandleScanResult();\n"
    )
    event_replacement = (
        "    } else if (event_id == WIFI_EVENT_SCAN_DONE) {\n"
        "        if (g_admin_wifi_scan_active.exchange(false)) {\n"
        "            if (g_admin_wifi_scan_events != nullptr) {\n"
        "                xEventGroupSetBits(g_admin_wifi_scan_events, kAdminWifiScanDone);\n"
        "            }\n"
        "            return;\n"
        "        }\n"
        "        xEventGroupSetBits(this_->event_group_, WIFI_EVENT_SCAN_DONE_BIT);\n"
        "        this_->HandleScanResult();\n"
    )
    if event_replacement not in station:
        replace_once(source, event_anchor, event_replacement)

    method_anchor = "void WifiStation::StartScan() {\n"
    method = (
        "esp_err_t WifiStation::ScanAccessPoints(std::vector<wifi_ap_record_t>& records) {\n"
        "    std::lock_guard<std::mutex> lock(g_admin_wifi_scan_mutex);\n"
        "    records.clear();\n"
        "\n"
        "    wifi_ap_record_t current_ap{};\n"
        "    if (esp_wifi_sta_get_ap_info(&current_ap) != ESP_OK ||\n"
        "        g_admin_wifi_scan_active.load()) {\n"
        "        return ESP_ERR_INVALID_STATE;\n"
        "    }\n"
        "\n"
        "    if (g_admin_wifi_scan_events == nullptr) {\n"
        "        g_admin_wifi_scan_events = xEventGroupCreate();\n"
        "        if (g_admin_wifi_scan_events == nullptr) return ESP_ERR_NO_MEM;\n"
        "    }\n"
        "    xEventGroupClearBits(g_admin_wifi_scan_events, kAdminWifiScanDone);\n"
        "    g_admin_wifi_scan_active.store(true);\n"
        "\n"
        "    wifi_scan_config_t config{};\n"
        "    config.scan_type = WIFI_SCAN_TYPE_ACTIVE;\n"
        "    config.show_hidden = true;\n"
        "    config.scan_time.active.min = 100;\n"
        "    config.scan_time.active.max = 200;\n"
        "    const esp_err_t start_result = esp_wifi_scan_start(&config, false);\n"
        "    if (start_result != ESP_OK) {\n"
        "        g_admin_wifi_scan_active.store(false);\n"
        "        return start_result;\n"
        "    }\n"
        "\n"
        "    const EventBits_t bits = xEventGroupWaitBits(\n"
        "        g_admin_wifi_scan_events, kAdminWifiScanDone, pdTRUE, pdFALSE,\n"
        "        pdMS_TO_TICKS(8000));\n"
        "    if ((bits & kAdminWifiScanDone) == 0) {\n"
        "        // Keep the external-scan flag set until SCAN_DONE is consumed;\n"
        "        // otherwise the station manager could mistake this for a reconnect scan.\n"
        "        esp_wifi_scan_stop();\n"
        "        return ESP_ERR_TIMEOUT;\n"
        "    }\n"
        "\n"
        "    uint16_t available = 0;\n"
        "    esp_err_t result = esp_wifi_scan_get_ap_num(&available);\n"
        "    if (result != ESP_OK) return result;\n"
        "    uint16_t count = std::min<uint16_t>(available, 20);\n"
        "    if (count == 0) return ESP_OK;\n"
        "\n"
        "    records.resize(count);\n"
        "    result = esp_wifi_scan_get_ap_records(&count, records.data());\n"
        "    if (result != ESP_OK) {\n"
        "        records.clear();\n"
        "        return result;\n"
        "    }\n"
        "    records.resize(count);\n"
        "    std::sort(records.begin(), records.end(), [](const wifi_ap_record_t& left, const wifi_ap_record_t& right) {\n"
        "        return left.rssi > right.rssi;\n"
        "    });\n"
        "    return ESP_OK;\n"
        "}\n"
        "\n"
        "void WifiStation::StartScan() {\n"
    )
    if method not in station:
        replace_once(source, method_anchor, method)
    print("Added bounded station-mode Wi-Fi scan API with reconnect-event isolation.")


patch_station_admin_scan()

print("ChatAI TPIOS board overlay applied.")
