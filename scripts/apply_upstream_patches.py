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

# Use the ChatAI TPIOS 16 MB layout for both the USB migration image and all
# subsequent OTA builds. The existing OTA artifact flow remains application-only.
partition_source = ROOT / "firmware" / "partitions" / "chatai-tpios-16m.csv"
partition_target = UPSTREAM / "partitions" / "chatai-tpios-16m.csv"
if not partition_source.is_file():
    raise SystemExit(f"ChatAI partition table is missing: {partition_source}")
partition_target.parent.mkdir(parents=True, exist_ok=True)
shutil.copy2(partition_source, partition_target)
replace_once(
    UPSTREAM / "sdkconfig.defaults",
    'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions/v2/16m.csv"',
    'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions/chatai-tpios-16m.csv"',
)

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
    "  joltwallet/littlefs:\n"
    "    version: ==1.23.4\n"
    "    rules:\n"
    "    - if: $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} == True\n"
    "  espressif/mdns: ^1.15.1\n",
)


# Keep board-incompatible drivers, unused codec implementations, legacy
# chatbot transports, and non-OLED display stacks out of ChatAI TPIOS only.
# Upstream files remain untouched; every other board keeps its original build.
replace_once(
    cmake,
    'set(MAIN_PRIV_REQUIRES_EXTRA "")\n',
    '# ChatAI TPIOS is Wi-Fi/audio-only: omit unused camera, video, USB-RNDIS, and ML307 sources.\n'
    'if(CONFIG_BOARD_TYPE_CHAT_AI_TPIOS)\n'
    '    list(REMOVE_ITEM SOURCES\n'
    '        "boards/common/ml307_board.cc"\n'
    '        "boards/common/nt26_board.cc"\n'
    '        "boards/common/dual_network_board.cc"\n'
    '        "boards/common/axp2101.cc"\n'
    '        "boards/common/sy6970.cc"\n'
    '        "boards/common/knob.cc"\n'
    '        "audio/codecs/box_audio_codec.cc"\n'
    '        "audio/codecs/es8311_audio_codec.cc"\n'
    '        "audio/codecs/es8374_audio_codec.cc"\n'
    '        "audio/codecs/es8388_audio_codec.cc"\n'
    '        "audio/codecs/es8389_audio_codec.cc"\n'
    '        "audio/codecs/dummy_audio_codec.cc"\n'
    '        "led/circular_strip.cc"\n'
    '        "led/gpio_led.cc"\n'
    '        "display/lcd_display.cc"\n'
    '        "display/emote_display.cc"\n'
    '        "boards/common/esp_video.cc"\n'
    '        "boards/common/rndis_board.cc"\n'
    '        "boards/common/esp32_camera.cc"\n'
    '        "protocols/mqtt_protocol.cc"\n'
    '        "protocols/websocket_protocol.cc"\n'
    '    )\n'
    'endif()\n'
    'set(MAIN_PRIV_REQUIRES_EXTRA "")\n',
)

# Exclude unrelated display, touch, sensor, and board-vendor components for
# ChatAI TPIOS. The OLED still uses upstream LVGL, esp_lvgl_port, and xiaozhi-fonts.
def exclude_manifest_dependency(name: str, version: str) -> None:
    replace_once(
        manifest,
        f"  {name}: {version}\n",
        f"  {name}:\n"
        f"    version: {version}\n"
        "    rules:\n"
        "    - if: $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n",
    )

for dependency, version in [
    ("waveshare/esp_lcd_sh8601", "1.0.2"),
    ("espressif/esp_lcd_co5300", "^2.1.0"),
    ("espressif/esp_lcd_ili9341", "^2.1.0"),
    ("espressif/esp_lcd_gc9a01", "~2.0.4"),
    ("espressif/esp_lcd_st77916", "^2.0.2"),
    ("espressif/esp_lcd_axs15231b", "^2.1.0"),
    ("espressif/esp_lcd_spd2010", "^2.0.0~1"),
    ("espressif/esp_io_expander_tca9554", "~2.0.3"),
    ("waveshare/custom_io_expander_ch32v003", "^2.0.0"),
    ("espressif/esp_lcd_panel_io_additions", "^1.0.1~1"),
    ("78/esp_lcd_nv3023", "==1.0.1"),
    ("espressif/esp_lcd_st77922", "^2.0.2"),
    ("espressif/esp_lcd_touch_ft5x06", "^1.1.1"),
    ("espressif/esp_lcd_touch_gt911", "^1.2.1"),
    ("espressif/esp_lcd_touch_gt1151", "^1.1.1"),
    ("waveshare/esp_lcd_touch_cst9217", "^1.0.3"),
    ("espressif/esp_lcd_touch_cst816s", "^1.1.2"),
    ("espressif/esp_io_expander_tca95xx_16bit", "^2.0.2"),
    ("espressif/esp_lcd_touch_st7123", "^1.0.2"),
    ("espressif2022/image_player", "^1.1.1"),
    ("espressif2022/esp_emote_expression", "^1.0.2"),
    ("espressif/knob", "^1.1.0"),
    ("m5stack/m5ioe1", "^1.0.9"),
    ("m5stack/m5pm1", "^1.0.7"),
    ("cube32esp/xpowerslib", "^0.3.3"),
]:
    exclude_manifest_dependency(dependency, version)

replace_once(
    manifest,
    "  espressif/bq27220:\n    public: true\n    version: '*'\n",
    "  espressif/bq27220:\n    public: true\n    version: '*'\n    rules:\n    - if: $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n",
)

replace_once(
    manifest,
    '  txp666/otto-emoji-gif-component:\n'
    '    version: ^1.4.0\n'
    '    rules:\n'
    '    - if: target in [esp32s3]\n',
    '  txp666/otto-emoji-gif-component:\n'
    '    version: ^1.4.0\n'
    '    rules:\n'
    '    - if: target in [esp32s3] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)


# The NT26 and dual-network sources are not part of this Wi-Fi-only board.
replace_once(
    manifest,
    '  78/uart-eth-modem:\n'
    '    version: ~0.7.1\n'
    '    rules:\n'
    '    - if: target not in [esp32]\n',
    '  78/uart-eth-modem:\n'
    '    version: ~0.7.1\n'
    '    rules:\n'
    '    - if: target not in [esp32] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)

# Keep ESP32-S3 LCD/touch and hub components out of this OLED-only target.
# Keep esp_image_effects enabled: lvgl_display.cc references image_to_jpeg_cb,
# implemented by image_to_jpeg.cpp. Removing either side breaks final linking.

replace_once(
    manifest,
    '  espressif/esp_lcd_st7701:\n'
    '    version: ^2.0.2~2\n'
    '    rules:\n'
    '    - if: target in [esp32s3, esp32p4]\n',
    '  espressif/esp_lcd_st7701:\n'
    '    version: ^2.0.2~2\n'
    '    rules:\n'
    '    - if: target in [esp32s3, esp32p4] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)
replace_once(
    manifest,
    '  espressif/esp_lcd_st7796:\n'
    '    version: ~1.4.0\n'
    '    rules:\n'
    '    - if: target in [esp32, esp32s2, esp32s3, esp32p4]\n',
    '  espressif/esp_lcd_st7796:\n'
    '    version: ~1.4.0\n'
    '    rules:\n'
    '    - if: target in [esp32, esp32s2, esp32s3, esp32p4] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)
replace_once(
    manifest,
    '  esphome/esp-hub75:\n'
    '    version: ^0.3.6\n'
    '    rules:\n'
    '    - if: target in [esp32p4, esp32s3]\n',
    '  esphome/esp-hub75:\n'
    '    version: ^0.3.6\n'
    '    rules:\n'
    '    - if: target in [esp32p4, esp32s3] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)
replace_once(
    manifest,
    '  espressif/bmi270_sensor:\n'
    '    version: ^0.1.2\n'
    '    rules:\n'
    '    - if: target in [esp32s3, esp32c5]\n',
    '  espressif/bmi270_sensor:\n'
    '    version: ^0.1.2\n'
    '    rules:\n'
    '    - if: target in [esp32s3, esp32c5] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)

# Match Component Manager dependencies to the ChatAI-only CMake exclusion.
# Keep 78/esp-ml307 as the shared WebSocket transport used by Gemini Live.
# Its ML307 board driver is excluded above; the component also provides
# web_socket.h/web_socket.cc and must remain available to the Gemini protocol.
replace_once(
    manifest,
    '  78/esp-ml307:\n'
    '    version: ~3.8.2\n'
    '    rules:\n'
    '    - if: target not in [esp32] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
    '  78/esp-ml307: ~3.8.2\n',
)
# uart-uhci is a transitive dependency of 78/esp-ml307 and is retained
# with that shared WebSocket component; do not exclude it for ChatAI TPIOS.
# The NT26 and dual-network board sources are removed above for ChatAI TPIOS,
# so their UART Ethernet modem dependency is not needed by this Wi-Fi-only board.
replace_once(
    manifest,
    '  espressif/esp32-camera:\n    version: ^2.1.7\n    rules:\n    - if: target in [esp32s3]\n',
    '  espressif/esp32-camera:\n    version: ^2.1.7\n    rules:\n    - if: target in [esp32s3] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)
replace_once(
    manifest,
    '  espressif/esp_video:\n    version: ^2.4.1\n    rules:\n    - if: target in [esp32c5, esp32p4, esp32s3, esp32s31]\n    matches:\n    - if: target in [esp32p4, esp32s3, esp32s31]\n',
    '  espressif/esp_video:\n    version: ^2.4.1\n    rules:\n    - if: target in [esp32c5, esp32p4, esp32s3, esp32s31] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n    matches:\n    - if: target in [esp32p4, esp32s3, esp32s31] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)
replace_once(
    manifest,
    '  wvirgil123/sscma_client:\n    version: ~1.0.4\n    rules:\n    - if: target in [esp32s3]\n',
    '  wvirgil123/sscma_client:\n    version: ~1.0.4\n    rules:\n    - if: target in [esp32s3] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)
replace_once(
    manifest,
    '  espressif/iot_usbh_rndis:\n    version: ^0.3.1\n    rules:\n    - if: target in [esp32s3, esp32p4]\n',
    '  espressif/iot_usbh_rndis:\n    version: ^0.3.1\n    rules:\n    - if: target in [esp32s3, esp32p4] && $CONFIG{BOARD_TYPE_CHAT_AI_TPIOS} != True\n',
)

replace_once(
    cmake,
    'set(MAIN_PRIV_REQUIRES_EXTRA "")\n',
    'set(MAIN_PRIV_REQUIRES_EXTRA "")\n'
    'set(MAIN_EMBED_TXTFILES "")\n'
    'if(CONFIG_BOARD_TYPE_CHAT_AI_TPIOS)\n'
    '    list(APPEND MAIN_EMBED_TXTFILES "boards/chatai-tpios/web_admin.html")\n'
    'endif()\n'
    'list(APPEND MAIN_PRIV_REQUIRES_EXTRA esp_http_server esp_http_client mdns efuse esp_partition spiffs)\n'
    'if(CONFIG_BOARD_TYPE_CHAT_AI_TPIOS)\n'
    '    list(APPEND MAIN_PRIV_REQUIRES_EXTRA joltwallet__littlefs)\n'
    'endif()\n',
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


replace_once(
    UPSTREAM / "main" / "application.cc",
    '#include "mqtt_protocol.h"\n#include "settings.h"\n',
    '#include "settings.h"\n',
)

replace_once(
    UPSTREAM / "main" / "application.cc",
    '#include "websocket_protocol.h"\n#include "gemini_live_protocol.h"\n#include <esp_ota_ops.h>\n',
    '#include "gemini_live_protocol.h"\n#include <esp_ota_ops.h>\n',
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

# Confirm OTA only after protocol activation reports no startup error.
# Keep the image pending-verify when initialization has raised MAIN_EVENT_ERROR.
replace_once(
    UPSTREAM / "main" / "application.cc",
    '    if (!has_error) {\n'
    '        auto display = Board::GetInstance().GetDisplay();\n'
    '        std::string message = std::string(Lang::Strings::VERSION) + ota_->GetCurrentVersion();\n'
    '        display->ShowNotification(message.c_str());\n'
    '        display->SetChatMessage("system", "");\n'
    '    }\n'
    '\n'
    '    // Release OTA object after activation is complete\n',
    '    if (!has_error) {\n'
    '        auto display = Board::GetInstance().GetDisplay();\n'
    '        std::string message = std::string(Lang::Strings::VERSION) + ota_->GetCurrentVersion();\n'
    '        display->ShowNotification(message.c_str());\n'
    '        display->SetChatMessage("system", "");\n'
    '        const esp_partition_t* running_partition = esp_ota_get_running_partition();\n'
    '        esp_ota_img_states_t ota_state{};\n'
    '        if (running_partition != nullptr &&\n'
    '            esp_ota_get_state_partition(running_partition, &ota_state) == ESP_OK &&\n'
    '            ota_state == ESP_OTA_IMG_PENDING_VERIFY) {\n'
    '            const esp_err_t confirm_result = esp_ota_mark_app_valid_cancel_rollback();\n'
    '            if (confirm_result == ESP_OK) {\n'
    '                ESP_LOGI(TAG, "OTA confirmed after activation completed without startup error");\n'
    '            } else {\n'
    '                ESP_LOGE(TAG, "OTA confirmation failed: %s", esp_err_to_name(confirm_result));\n'
    '            }\n'
    '        }\n'
    '    }\n'
    '\n'
    '    // Release OTA object after activation is complete\n',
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

# Disable Bluetooth completely in this firmware build.
# Remove legacy ChatAI NimBLE/controller overrides before writing the explicit
# Kconfig disable. The board source remains present but compiles only stubs.
bt_defaults = UPSTREAM / "sdkconfig.defaults.esp32s3"
if not bt_defaults.is_file():
    raise SystemExit(f"ESP32-S3 sdkconfig defaults not found: {bt_defaults}")
bt_current = bt_defaults.read_text(encoding="utf-8")
bt_symbols = (
    "CONFIG_BT_ENABLED=",
    "CONFIG_BT_NIMBLE_ENABLED=",
    "CONFIG_BT_CONTROLLER_ENABLED=",
    "CONFIG_BT_NIMBLE_ROLE_OBSERVER=",
    "CONFIG_BT_NIMBLE_HOST_QUEUE_CONG_CHECK=",
    "CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=",
    "CONFIG_BT_NIMBLE_PINNED_TO_CORE_1=",
    "CONFIG_BT_CTRL_PINNED_TO_CORE_1=",
    "CONFIG_BT_CTRL_BLE_MAX_ACT=",
)
bt_lines = [
    line for line in bt_current.splitlines()
    if not line.startswith(bt_symbols)
    and line not in (
        "# ChatAI TPIOS: active BLE scan (Scan Response enabled) with Wi-Fi coexistence",
        "# ChatAI TPIOS: Bluetooth host/controller libraries are excluded.",
        "# ChatAI TPIOS: Bluetooth is intentionally excluded from this firmware.",
        "# CONFIG_BT_ENABLED is not set",
        "# CONFIG_BT_NIMBLE_ENABLED is not set",
        "# CONFIG_BT_CONTROLLER_ENABLED is not set",
    )
]
bt_lines.extend([
    "",
    "# ChatAI TPIOS: Bluetooth host/controller libraries are excluded.",
    "# CONFIG_BT_ENABLED is not set",
    "# CONFIG_BT_NIMBLE_ENABLED is not set",
    "# CONFIG_BT_CONTROLLER_ENABLED is not set",
])
bt_defaults.write_text("\n".join(bt_lines).rstrip() + "\n", encoding="utf-8")



# Add Gemini Live recovery callbacks to the pinned upstream Application without editing generated sources.
def patch_gemini_recovery_callbacks() -> None:
    protocol_header = UPSTREAM / "main" / "protocols" / "protocol.h"
    application = UPSTREAM / "main" / "application.cc"

    replace_once(
        protocol_header,
        "    void OnDisconnected(std::function<void()> callback);\n",
        "    void OnDisconnected(std::function<void()> callback);\n"
        "    void OnAudioChannelRecovered(std::function<void()> callback) { on_audio_channel_recovered_ = callback; }\n"
        "    virtual bool IsRecovering() const { return false; }\n",
    )
    replace_once(
        protocol_header,
        "    std::function<void()> on_disconnected_;\n",
        "    std::function<void()> on_disconnected_;\n"
        "    std::function<void()> on_audio_channel_recovered_;\n",
    )
    replace_once(
        application,
        '    protocol_->OnNetworkError([this](const std::string& message) {\n'
        '        last_error_message_ = message;\n'
        '        xEventGroupSetBits(event_group_, MAIN_EVENT_ERROR);\n'
        '    });\n',
        '    protocol_->OnNetworkError([this](const std::string& message) {\n'
        '        if (protocol_ && protocol_->IsRecovering()) return;\n'
        '        last_error_message_ = message;\n'
        '        xEventGroupSetBits(event_group_, MAIN_EVENT_ERROR);\n'
        '    });\n',
    )
    replace_once(
        application,
        '    protocol_->OnAudioChannelClosed([this, &board]() {\n'
        '        board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);\n'
        '        Schedule([this]() {\n'
        '            auto display = Board::GetInstance().GetDisplay();\n'
        '            display->SetChatMessage("system", "");\n'
        '            SetDeviceState(kDeviceStateIdle);\n'
        '        });\n'
        '    });\n',
        '    protocol_->OnAudioChannelClosed([this, &board]() {\n'
        '        if (protocol_ && protocol_->IsRecovering()) return;\n'
        '        board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);\n'
        '        Schedule([this]() {\n'
        '            auto display = Board::GetInstance().GetDisplay();\n'
        '            display->SetChatMessage("system", "");\n'
        '            SetDeviceState(kDeviceStateIdle);\n'
        '        });\n'
        '    });\n'
        '    protocol_->OnAudioChannelRecovered([this]() {\n'
        '        Schedule([this]() {\n'
        '            if (!protocol_ || !protocol_->IsAudioChannelOpened()) return;\n'
        '            if (GetDeviceState() == kDeviceStateListening) {\n'
        '                protocol_->SendStartListening(listening_mode_);\n'
        '            } else if (GetDeviceState() == kDeviceStateSpeaking) {\n'
        '                SetListeningMode(listening_mode_);\n'
        '            }\n'
        '        });\n'
        '    });\n',
    )


patch_gemini_recovery_callbacks()

# Set the device's local civil time to Vietnam (UTC+7) before application
# startup. SNTP keeps the system epoch in UTC; localtime()/strftime() apply
# this timezone for OLED and other local-time presentation.
# POSIX TZ signs are reversed, so ICT-7 means UTC+07:00 (no DST).
main_cc = UPSTREAM / "main" / "main.cc"
replace_once(
    main_cc,
    '#include <freertos/task.h>\n',
    '#include <freertos/task.h>\n'
    '#include <stdlib.h>\n'
    '#include <time.h>\n',
)
replace_once(
    main_cc,
    'extern "C" void app_main(void)\n{\n',
    'extern "C" void app_main(void)\n{\n'
    '    // ChatAI TPIOS: Vietnam local time (ICT, UTC+7); system epoch remains UTC.\n'
    '    setenv("TZ", "ICT-7", 1);\n'
    '    tzset();\n',
)
print("ChatAI TPIOS board overlay applied.")


# Render the standby flip clock through the existing LVGL OLED and one-second clock event.
# No second display driver, task, timer, Wi-Fi client or NTP client is created.
def patch_oled_digital_clock() -> None:
    oled_header = UPSTREAM / "main" / "display" / "oled_display.h"
    oled_source = UPSTREAM / "main" / "display" / "oled_display.cc"
    lvgl_source = UPSTREAM / "main" / "display" / "lvgl_display" / "lvgl_display.cc"

    replace_once(
        oled_header,
        "    lv_obj_t* chat_message_label_ = nullptr;\n",
        "    lv_obj_t* chat_message_label_ = nullptr;\n"
        "    lv_obj_t* digital_clock_row_ = nullptr;\n"
        "    lv_obj_t* digital_clock_digits_[6] = {};\n"
        "    lv_obj_t* digital_clock_date_ = nullptr;\n"
        "    lv_obj_t* digital_clock_date_parts_[4] = {};\n"
        "    struct DigitFlipState { lv_obj_t* label = nullptr; char next_value = ' '; bool switched = false; };\n"
        "    DigitFlipState digit_flip_states_[6] = {};\n"
        "    char displayed_time_[7] = {};\n"
        "    bool digital_clock_initialized_ = false;\n",
    )
    replace_once(
        oled_header,
        "    virtual void SetupUI() override;\n",
        "    virtual void SetupUI() override;\n"
        "    virtual void UpdateStatusBar(bool update_all = false) override;\n"
        "    static void AnimateDigitFlip(void* var, int32_t value);\n",
    )
    replace_once(
        oled_source,
        '#include "oled_display.h"\n',
        '#include "oled_display.h"\n'
        '#include "application.h"\n'
        '#include <cstdio>\n'
        '#include <ctime>\n'
        '#include <cstring>\n',
    )

    # Remove only the old HH:MM status-label clock. Network and battery icons remain unchanged.
    replace_once(
        lvgl_source,
        "    // Update time — show HH:MM when idle; refresh immediately on state\n"
        "    // transitions (update_all=true) and on every minute change thereafter.\n"
        "    if (app.GetDeviceState() == kDeviceStateIdle) {\n"
        "        time_t now = time(NULL);\n"
        "        struct tm* tm_now = localtime(&now);\n"
        "        if (tm_now->tm_year >= 2025 - 1900) {\n"
        "            int cur_min = tm_now->tm_hour * 60 + tm_now->tm_min;\n"
        "            if (update_all || cur_min != last_displayed_clock_min_) {\n"
        "                last_displayed_clock_min_ = cur_min;\n"
        "                char time_str[16];\n"
        "                strftime(time_str, sizeof(time_str), \"%H:%M\", tm_now);\n"
        "                SetStatus(time_str);\n"
        "            }\n"
        "        } else {\n"
        "            ESP_LOGW(TAG, \"System time not set (tm_year=%d)\", tm_now->tm_year);\n"
        "        }\n"
        "    } else {\n"
        "        // Reset so the clock re-appears immediately when idle resumes.\n"
        "        last_displayed_clock_min_ = -1;\n"
        "    }\n",
        "    // ChatAI TPIOS renders its flip clock in the OLED content area.\n",
    )

    # Add six inverted digit tiles in three paired groups, followed by a compact segmented date row.
    oled_text = oled_source.read_text(encoding="utf-8")
    setup_marker = "    lv_obj_add_flag(low_battery_popup_, LV_OBJ_FLAG_HIDDEN);\n"
    setup_end = "\n}\n\nvoid OledDisplay::SetupUI_128x32() {"
    if oled_text.count(setup_marker) != 1 or oled_text.count(setup_end) != 1:
        raise SystemExit("Expected unique OLED setup anchors for flip clock")
    clock_ui = (
        "\n\n    digital_clock_row_ = lv_obj_create(container_);\n"
        "    lv_obj_set_size(digital_clock_row_, LV_HOR_RES, 36);\n"
        "    lv_obj_set_style_bg_opa(digital_clock_row_, LV_OPA_TRANSP, 0);\n"
        "    lv_obj_set_style_border_width(digital_clock_row_, 0, 0);\n"
        "    lv_obj_set_style_pad_all(digital_clock_row_, 0, 0);\n"
        "    lv_obj_set_style_pad_column(digital_clock_row_, 4, 0);\n"
        "    lv_obj_set_flex_flow(digital_clock_row_, LV_FLEX_FLOW_ROW);\n"
        "    lv_obj_set_flex_align(digital_clock_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);\n"
        "    lv_obj_align(digital_clock_row_, LV_ALIGN_TOP_MID, 0, 0);\n"
        "    lv_obj_t* digit_group = nullptr;\n"
        "    for (int i = 0; i < 6; ++i) {\n"
        "        if ((i % 2) == 0) {\n"
        "            digit_group = lv_obj_create(digital_clock_row_);\n"
        "            lv_obj_set_size(digit_group, 38, 36);\n"
        "            lv_obj_set_style_bg_opa(digit_group, LV_OPA_TRANSP, 0);\n"
        "            lv_obj_set_style_border_width(digit_group, 0, 0);\n"
        "            lv_obj_set_style_pad_all(digit_group, 0, 0);\n"
        "            lv_obj_set_style_pad_column(digit_group, 2, 0);\n"
        "            lv_obj_set_flex_flow(digit_group, LV_FLEX_FLOW_ROW);\n"
        "            lv_obj_set_flex_align(digit_group, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);\n"
        "        }\n"
        "        lv_obj_t* digit_tile = lv_obj_create(digit_group);\n"
        "        lv_obj_set_size(digit_tile, 18, 36);\n"
        "        lv_obj_set_style_bg_color(digit_tile, lv_color_white(), 0);\n"
        "        lv_obj_set_style_bg_opa(digit_tile, LV_OPA_COVER, 0);\n"
        "        lv_obj_set_style_border_width(digit_tile, 0, 0);\n"
        "        lv_obj_set_style_radius(digit_tile, 2, 0);\n"
        "        lv_obj_set_style_pad_all(digit_tile, 0, 0);\n"
        "        digital_clock_digits_[i] = lv_label_create(digit_tile);\n"
        "        lv_obj_set_size(digital_clock_digits_[i], 18, 36);\n"
        "        lv_obj_set_style_bg_opa(digital_clock_digits_[i], LV_OPA_TRANSP, 0);\n"
        "        lv_obj_set_style_text_color(digital_clock_digits_[i], lv_color_black(), 0);\n"
        "        lv_obj_set_style_text_align(digital_clock_digits_[i], LV_TEXT_ALIGN_CENTER, 0);\n"
        "        lv_obj_set_style_transform_pivot_y(digital_clock_digits_[i], 18, 0);\n"
        "        lv_obj_set_style_transform_scale_x(digital_clock_digits_[i], 358, 0);\n"
        "        lv_obj_set_style_transform_scale_y(digital_clock_digits_[i], 512, 0);\n"
        "        lv_label_set_text(digital_clock_digits_[i], \"0\");\n"
        "        digit_flip_states_[i].label = digital_clock_digits_[i];\n"
        "    }\n"
        "    lv_obj_add_flag(digital_clock_row_, LV_OBJ_FLAG_HIDDEN);\n"
        "\n"
        "    digital_clock_date_ = lv_obj_create(container_);\n"
        "    lv_obj_set_size(digital_clock_date_, LV_HOR_RES, 12);\n"
        "    lv_obj_set_style_bg_opa(digital_clock_date_, LV_OPA_TRANSP, 0);\n"
        "    lv_obj_set_style_border_width(digital_clock_date_, 0, 0);\n"
        "    lv_obj_set_style_pad_all(digital_clock_date_, 0, 0);\n"
        "    lv_obj_set_style_pad_column(digital_clock_date_, 3, 0);\n"
        "    lv_obj_set_flex_flow(digital_clock_date_, LV_FLEX_FLOW_ROW);\n"
        "    lv_obj_set_flex_align(digital_clock_date_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);\n"
        "    lv_obj_align(digital_clock_date_, LV_ALIGN_BOTTOM_MID, 0, 0);\n"
        "    const int date_widths[4] = {34, 18, 18, 26};\n"
        "    for (int i = 0; i < 4; ++i) {\n"
        "        digital_clock_date_parts_[i] = lv_label_create(digital_clock_date_);\n"
        "        lv_obj_set_size(digital_clock_date_parts_[i], date_widths[i], 12);\n"
        "        lv_obj_set_style_bg_color(digital_clock_date_parts_[i], i == 3 ? lv_color_black() : lv_color_white(), 0);\n"
        "        lv_obj_set_style_bg_opa(digital_clock_date_parts_[i], LV_OPA_COVER, 0);\n"
        "        lv_obj_set_style_text_color(digital_clock_date_parts_[i], i == 3 ? lv_color_white() : lv_color_black(), 0);\n"
        "        lv_obj_set_style_text_align(digital_clock_date_parts_[i], LV_TEXT_ALIGN_CENTER, 0);\n"
        "        lv_obj_set_style_radius(digital_clock_date_parts_[i], 2, 0);\n"
        "        lv_obj_set_style_pad_all(digital_clock_date_parts_[i], 0, 0);\n"
        "        lv_obj_set_style_transform_scale_x(digital_clock_date_parts_[i], 205, 0);\n"
        "        lv_obj_set_style_transform_scale_y(digital_clock_date_parts_[i], 205, 0);\n"
        "    }\n"
        "    lv_label_set_text(digital_clock_date_parts_[0], \"----\");\n"
        "    lv_label_set_text(digital_clock_date_parts_[1], \"--\");\n"
        "    lv_label_set_text(digital_clock_date_parts_[2], \"--\");\n"
        "    lv_label_set_text(digital_clock_date_parts_[3], \"T--\");\n"
        "    lv_obj_add_flag(digital_clock_date_, LV_OBJ_FLAG_HIDDEN);\n"
    )
    if "digital_clock_row_ = lv_obj_create(container_)" not in oled_text:
        oled_text = oled_text.replace(setup_marker, setup_marker + clock_ui, 1)
        oled_source.write_text(oled_text, encoding="utf-8")

    replace_once(
        oled_source,
        "bool OledDisplay::SetEmotion(const char* emotion) {",
        "void OledDisplay::AnimateDigitFlip(void* var, int32_t value) {\n"
        "    auto* state = static_cast<DigitFlipState*>(var);\n"
        "    if (state == nullptr || state->label == nullptr) return;\n"
        "    int32_t scale = 0;\n"
        "    if (value < 512) {\n"
        "        scale = 512 - value;\n"
        "    } else {\n"
        "        if (!state->switched) {\n"
        "            char digit[2] = {state->next_value, '\\0'};\n"
        "            lv_label_set_text(state->label, digit);\n"
        "            state->switched = true;\n"
        "        }\n"
        "        scale = value - 512;\n"
        "    }\n"
        "    if (scale < 0) scale = 0;\n"
        "    if (scale > 512) scale = 512;\n"
        "    lv_obj_set_style_transform_scale_y(state->label, scale, 0);\n"
        "}\n\n"
        "void OledDisplay::UpdateStatusBar(bool update_all) {\n"
        "    LvglDisplay::UpdateStatusBar(update_all);\n"
        "    if (height_ != 64 || digital_clock_row_ == nullptr || digital_clock_date_ == nullptr) return;\n"
        "\n"
        "    const bool idle = Application::GetInstance().GetDeviceState() == kDeviceStateIdle;\n"
        "    DisplayLockGuard lock(this);\n"
        "    if (!lock) return;\n"
        "    if (!idle) {\n"
        "        if (status_label_ != nullptr && (notification_label_ == nullptr || lv_obj_has_flag(notification_label_, LV_OBJ_FLAG_HIDDEN))) lv_obj_remove_flag(status_label_, LV_OBJ_FLAG_HIDDEN);\n"
        "        for (int i = 0; i < 6; ++i) {\n"
        "            lv_anim_delete(&digit_flip_states_[i], AnimateDigitFlip);\n"
        "            digit_flip_states_[i].switched = false;\n"
        "            lv_obj_set_style_transform_scale_y(digital_clock_digits_[i], 512, 0);\n"
        "        }\n"
        "        digital_clock_initialized_ = false;\n"
        "        lv_obj_add_flag(digital_clock_row_, LV_OBJ_FLAG_HIDDEN);\n"
        "        lv_obj_add_flag(digital_clock_date_, LV_OBJ_FLAG_HIDDEN);\n"
        "        if (content_ != nullptr) lv_obj_remove_flag(content_, LV_OBJ_FLAG_HIDDEN);\n"
        "        return;\n"
        "    }\n"
        "\n"
        "    if (status_label_ != nullptr) lv_obj_add_flag(status_label_, LV_OBJ_FLAG_HIDDEN);\n"
        "    if (content_ != nullptr) lv_obj_add_flag(content_, LV_OBJ_FLAG_HIDDEN);\n"
        "    lv_obj_remove_flag(digital_clock_row_, LV_OBJ_FLAG_HIDDEN);\n"
        "    lv_obj_remove_flag(digital_clock_date_, LV_OBJ_FLAG_HIDDEN);\n"
        "\n"
        "    const time_t now = time(nullptr);\n"
        "    struct tm local_time{};\n"
        "    if (localtime_r(&now, &local_time) == nullptr || local_time.tm_year < 125) {\n"
        "        for (int i = 0; i < 6; ++i) {\n"
        "            lv_anim_delete(&digit_flip_states_[i], AnimateDigitFlip);\n"
        "            digit_flip_states_[i].switched = false;\n"
        "            lv_obj_set_style_transform_scale_y(digital_clock_digits_[i], 512, 0);\n"
        "            const char* placeholder = \"0\";\n"
        "            lv_label_set_text(digital_clock_digits_[i], placeholder);\n"
        "        }\n"
        "        for (int i = 0; i < 4; ++i) lv_label_set_text(digital_clock_date_parts_[i], \"--\");\n"
        "        digital_clock_initialized_ = false;\n"
        "        return;\n"
        "    }\n"
        "\n"
        "    char current_time[7];\n"
        "    std::snprintf(current_time, sizeof(current_time), \"%02d%02d%02d\",\n"
        "                  local_time.tm_hour, local_time.tm_min, local_time.tm_sec);\n"
        "    if (!digital_clock_initialized_) {\n"
        "        for (int i = 0; i < 6; ++i) {\n"
        "            lv_anim_delete(&digit_flip_states_[i], AnimateDigitFlip);\n"
        "            digit_flip_states_[i].switched = false;\n"
        "            lv_obj_set_style_transform_scale_y(digital_clock_digits_[i], 512, 0);\n"
        "            char digit[2] = {current_time[i], '\\0'};\n"
        "            lv_label_set_text(digital_clock_digits_[i], digit);\n"
        "        }\n"
        "        std::memcpy(displayed_time_, current_time, sizeof(displayed_time_));\n"
        "        digital_clock_initialized_ = true;\n"
        "    } else {\n"
        "        for (int i = 0; i < 6; ++i) {\n"
        "            if (current_time[i] == displayed_time_[i]) continue;\n"
        "            auto& state = digit_flip_states_[i];\n"
        "            lv_anim_delete(&state, AnimateDigitFlip);\n"
        "            state.next_value = current_time[i];\n"
        "            state.switched = false;\n"
        "            lv_anim_t animation;\n"
        "            lv_anim_init(&animation);\n"
        "            lv_anim_set_var(&animation, &state);\n"
        "            lv_anim_set_exec_cb(&animation, AnimateDigitFlip);\n"
        "            lv_anim_set_values(&animation, 0, 1024);\n"
        "            lv_anim_set_duration(&animation, 260);\n"
        "            lv_anim_set_path_cb(&animation, lv_anim_path_linear);\n"
        "            lv_anim_start(&animation);\n"
        "            displayed_time_[i] = current_time[i];\n"
        "        }\n"
        "    }\n"
        "\n"
        "    char year_text[5], month_text[3], day_text[3], weekday_text[4];\n"
        "    std::snprintf(year_text, sizeof(year_text), \"%04d\", local_time.tm_year + 1900);\n"
        "    std::snprintf(month_text, sizeof(month_text), \"%02d\", local_time.tm_mon + 1);\n"
        "    std::snprintf(day_text, sizeof(day_text), \"%02d\", local_time.tm_mday);\n"
        "    std::snprintf(weekday_text, sizeof(weekday_text), local_time.tm_wday == 0 ? \"CN\" : \"T%d\", local_time.tm_wday == 0 ? 0 : local_time.tm_wday + 1);\n"
        "    lv_label_set_text(digital_clock_date_parts_[0], year_text);\n"
        "    lv_label_set_text(digital_clock_date_parts_[1], month_text);\n"
        "    lv_label_set_text(digital_clock_date_parts_[2], day_text);\n"
        "    lv_label_set_text(digital_clock_date_parts_[3], weekday_text);\n"
        "}\n\nbool OledDisplay::SetEmotion(const char* emotion) {",
    )


patch_oled_digital_clock()


# Set the ESP-IDF application descriptor version from the same value used
# for the OTA filename and release. SystemInfo::GetUserAgent() and Web Admin
# read esp_app_desc->version, which comes from PROJECT_VER (not a component
# compile definition). Keep this synchronized with firmware-version.txt.
root_cmake = UPSTREAM / "CMakeLists.txt"
replace_once(
    root_cmake,
    'set(PROJECT_VER "2.6.0")\nproject(xiaozhi)\n',
    'if(NOT DEFINED CHATAI_FIRMWARE_VERSION OR CHATAI_FIRMWARE_VERSION STREQUAL "")\n'
    '    message(FATAL_ERROR "CHATAI_FIRMWARE_VERSION must be provided by the firmware workflow")\n'
    'endif()\n'
    'set(PROJECT_VER "${CHATAI_FIRMWARE_VERSION}")\n'
    'project(xiaozhi)\n',
)


# Let esp_netif_sntp_init start the SNTP client using its default start=true.
# Avoid initializing it stopped and depending on a second start call. The
# client remains active across Wi-Fi reconnects and periodically resynchronizes.
def patch_sntp_time_sync() -> None:
    application = UPSTREAM / "main" / "application.cc"

    replace_once(
        application,
        '#include <esp_log.h>\n',
        '#include <esp_log.h>\n'
        '#include <esp_netif_sntp.h>\n'
        '#include <time.h>\n',
    )

    replace_once(
        application,
        'void Application::HandleNetworkConnectedEvent() {\n'
        '    ESP_LOGI(TAG, "Network connected");\n',
        'void Application::HandleNetworkConnectedEvent() {\n'
        '    ESP_LOGI(TAG, "Network connected");\n'
        '    static bool sntp_initialized = false;\n'
        '    if (!sntp_initialized) {\n'
        '        esp_sntp_config_t sntp_config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");\n'
        '        sntp_config.wait_for_sync = false;\n'
        '        sntp_config.sync_cb = [](struct timeval* tv) {\n'
        '            if (tv == nullptr) return;\n'
        '            const time_t synced_epoch = time(nullptr);\n'
        '            struct tm local_time{};\n'
        '            if (localtime_r(&synced_epoch, &local_time) == nullptr || local_time.tm_year < 125) {\n'
        '                ESP_LOGE(TAG, "SNTP callback fired but system clock is invalid (epoch=%lld)", static_cast<long long>(synced_epoch));\n'
        '                return;\n'
        '            }\n'
        '            ESP_LOGI(TAG, "System time synchronized via SNTP (ICT=%04d-%02d-%02d %02d:%02d:%02d)",\n'
        '                     local_time.tm_year + 1900, local_time.tm_mon + 1, local_time.tm_mday,\n'
        '                     local_time.tm_hour, local_time.tm_min, local_time.tm_sec);\n'
        '            auto display = Board::GetInstance().GetDisplay();\n'
        '            if (display) display->UpdateStatusBar(true);\n'
        '        };\n'
        '        const esp_err_t init_result = esp_netif_sntp_init(&sntp_config);\n'
        '        if (init_result == ESP_OK) {\n'
        '            sntp_initialized = true;\n'
        '            ESP_LOGI(TAG, "SNTP initialized and started (pool.ntp.org)");\n'
        '        } else if (init_result == ESP_ERR_INVALID_STATE) {\n'
        '            const esp_err_t start_result = esp_netif_sntp_start();\n'
        '            if (start_result == ESP_OK || start_result == ESP_ERR_INVALID_STATE) {\n'
        '                sntp_initialized = true;\n'
        '                ESP_LOGI(TAG, "Reused existing SNTP client (start result=%s)", esp_err_to_name(start_result));\n'
        '            } else {\n'
        '                ESP_LOGE(TAG, "Existing SNTP client could not be started: %s", esp_err_to_name(start_result));\n'
        '            }\n'
        '        } else {\n'
        '            ESP_LOGE(TAG, "SNTP initialization failed: %s (%d)", esp_err_to_name(init_result), static_cast<int>(init_result));\n'
        '        }\n'
        '    }\n',
    )


patch_sntp_time_sync()
