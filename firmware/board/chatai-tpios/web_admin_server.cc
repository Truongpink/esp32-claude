#include "web_admin_server.h"
#include "bluetooth_manager.h"
#include "prompt_store.h"
#include "music_player.h"
#include "../../protocols/ecc_shin_client.h"

#include "settings.h"
#include "board.h"
#include "audio_codec.h"
#include <esp_http_server.h>
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <mdns.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <esp_heap_caps.h>
#include <esp_chip_info.h>
#include <esp_timer.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <esp_log.h>
#include <wifi_manager.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <cJSON.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <utility>
#include <cstring>
#include <deque>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

extern const char web_admin_html_start[] asm("_binary_web_admin_html_start");
extern const char web_admin_html_end[] asm("_binary_web_admin_html_end");

#ifndef CHATAI_FIRMWARE_VERSION
#define CHATAI_FIRMWARE_VERSION "0"
#endif

namespace {
constexpr char TAG[] = "WebAdmin";
constexpr size_t kMaxBody = 4096; // Existing OTA body threshold remains unchanged.
constexpr size_t kMaxConfigBody = 32768; // Bounded JSON body for a 10,000-byte UTF-8 prompt.
constexpr size_t kMaxPromptBytes = PromptStore::kMaxPromptBytes;
EccShinClient ecc_memory_client;
std::mutex ecc_memory_mutex;
std::mutex ota_mutex;
httpd_handle_t server = nullptr;
std::mutex server_mutex;
std::atomic<bool> restart_requested{false};
std::atomic<bool> restart_armed{false};
std::mutex gemini_status_mutex;
GeminiRuntimeStatus gemini_runtime_status;
struct GeminiDiagnosticEntry { uint64_t time_ms; std::string event; std::string detail; };
std::mutex gemini_log_mutex;
std::deque<GeminiDiagnosticEntry> gemini_diagnostic_log;
constexpr size_t kMaxGeminiLogEntries = 32;
constexpr size_t kMaxGeminiLogDetail = 180;
constexpr size_t kMaxGeminiModelResponse = 96 * 1024;

struct GeminiModelOption {
    std::string id;
    std::string display_name;
};
std::mutex gemini_model_mutex;
std::vector<GeminiModelOption> gemini_models;
std::string gemini_model_error;
std::atomic<bool> gemini_model_refreshing{false};
std::atomic<uint32_t> gemini_model_generation{0};
uint64_t gemini_model_updated_ms = 0;

bool IsOtaBusy() {
    std::unique_lock<std::mutex> lock(ota_mutex, std::try_to_lock);
    return !lock.owns_lock();
}

bool IsFreeLiveModel(const std::string& id) {
    // Free-tier Live models verified against Google's published pricing page.
    // The API key's Models.list response is intersected with this list at runtime.
    return id == "gemini-3.8-live" ||
           id == "gemini-3.8-live-extended-thinking" ||
           id == "gemini-3.1-flash-live-preview";
}

struct GeminiModelFetchContext {
    std::string body;
    bool oversized = false;
    bool ota_aborted = false;
};

esp_err_t GeminiModelHttpEventHandler(esp_http_client_event_t* event) {
    if (event == nullptr) return ESP_FAIL;
    auto* context = static_cast<GeminiModelFetchContext*>(event->user_data);
    if (IsOtaBusy()) {
        if (context) context->ota_aborted = true;
        return ESP_FAIL;
    }
    if (event->event_id == HTTP_EVENT_ON_DATA && context && event->data && event->data_len > 0) {
        const size_t length = static_cast<size_t>(event->data_len);
        if (context->body.size() + length > kMaxGeminiModelResponse) {
            context->oversized = true;
            return ESP_FAIL;
        }
        context->body.append(static_cast<const char*>(event->data), length);
    }
    return ESP_OK;
}

void GeminiModelRefreshTask(void*) {
    const uint32_t generation = gemini_model_generation.load();
    std::string error;
    std::vector<GeminiModelOption> discovered;
    Settings settings("gemini", false);
    std::string api_key = settings.GetString("api_key");

    if (api_key.empty()) {
        error = "Hãy lưu Gemini API key trước khi tải danh sách model.";
    } else if (IsOtaBusy()) {
        error = "Tạm dừng tải model vì thiết bị đang thực hiện OTA.";
    } else {
        GeminiModelFetchContext context;
        esp_http_client_config_t config{};
        config.url = "https://generativelanguage.googleapis.com/v1beta/models?pageSize=1000";
        config.event_handler = GeminiModelHttpEventHandler;
        config.user_data = &context;
        config.timeout_ms = 7000;
        config.buffer_size = 2048;
        config.disable_auto_redirect = true;
        config.crt_bundle_attach = esp_crt_bundle_attach;

        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (client == nullptr) {
            std::fill(api_key.begin(), api_key.end(), '\0');
            api_key.clear();
            error = "Không khởi tạo được HTTPS client để hỏi Google Models API.";
        } else {
            const esp_err_t header_result = esp_http_client_set_header(
                client, "x-goog-api-key", api_key.c_str());
            const esp_err_t request_result = header_result == ESP_OK
                ? esp_http_client_perform(client) : header_result;
            const int status_code = esp_http_client_get_status_code(client);
            esp_http_client_cleanup(client);

            std::fill(api_key.begin(), api_key.end(), '\0');
            api_key.clear();

            if (context.ota_aborted || IsOtaBusy()) {
                error = "Đã dừng tải danh sách model để ưu tiên OTA.";
            } else if (context.oversized) {
                error = "Danh sách model Google vượt giới hạn phản hồi an toàn.";
            } else if (request_result != ESP_OK) {
                error = "Không tải được danh sách model từ Google: " +
                        std::string(esp_err_to_name(request_result));
            } else if (status_code != 200) {
                error = "Google Models API trả về HTTP " + std::to_string(status_code) +
                        ". Kiểm tra API key và quyền Gemini API.";
            } else {
                cJSON* root = cJSON_ParseWithLength(context.body.data(), context.body.size());
                const cJSON* models = root ? cJSON_GetObjectItemCaseSensitive(root, "models") : nullptr;
                if (!cJSON_IsArray(models)) {
                    error = "Google Models API không trả về danh sách models hợp lệ.";
                } else {
                    cJSON* item = nullptr;
                    cJSON_ArrayForEach(item, models) {
                        const cJSON* base_id = cJSON_GetObjectItemCaseSensitive(item, "baseModelId");
                        const cJSON* name = cJSON_GetObjectItemCaseSensitive(item, "name");
                        const cJSON* methods = cJSON_GetObjectItemCaseSensitive(item, "supportedGenerationMethods");
                        std::string model_id = cJSON_IsString(base_id) ? base_id->valuestring :
                            (cJSON_IsString(name) ? name->valuestring : "");
                        if (model_id.rfind("models/", 0) == 0) model_id.erase(0, 7);
                        if (!IsFreeLiveModel(model_id) || !cJSON_IsArray(methods)) continue;

                        bool supports_live = false;
                        cJSON* method = nullptr;
                        cJSON_ArrayForEach(method, methods) {
                            if (!cJSON_IsString(method)) continue;
                            std::string method_name = method->valuestring;
                            std::transform(method_name.begin(), method_name.end(), method_name.begin(),
                                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                            if (method_name == "bidigeneratecontent") {
                                supports_live = true;
                                break;
                            }
                        }
                        if (!supports_live) continue;

                        const cJSON* display = cJSON_GetObjectItemCaseSensitive(item, "displayName");
                        GeminiModelOption option;
                        option.id = std::move(model_id);
                        option.display_name = cJSON_IsString(display) && display->valuestring[0]
                            ? display->valuestring : option.id;
                        discovered.push_back(std::move(option));
                    }
                }
                if (root) cJSON_Delete(root);
                if (discovered.empty() && error.empty()) {
                    error = "Google không trả về model vừa hỗ trợ BidiGenerateContent vừa có Free Tier. Không tự đoán hoặc thêm model ngoài danh sách.";
                }
            }
        }
    }

    std::sort(discovered.begin(), discovered.end(), [](const GeminiModelOption& a, const GeminiModelOption& b) {
        auto rank = [](const std::string& id) {
            if (id == "gemini-3.8-live") return 0;
            if (id == "gemini-3.8-live-extended-thinking") return 1;
            return 2;
        };
        return rank(a.id) < rank(b.id);
    });
    {
        std::lock_guard<std::mutex> lock(gemini_model_mutex);
        if (generation == gemini_model_generation.load()) {
            if (!discovered.empty()) gemini_models = std::move(discovered);
            gemini_model_error = error;
            gemini_model_updated_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
        } else {
            // A new API key was saved while this request was in flight.
            // Leave the cache invalid so the next GET starts a fresh lookup.
            gemini_model_error = "API key changed during model lookup; refreshing with the new key.";
            gemini_model_updated_ms = 0;
        }
    }
    gemini_model_refreshing.store(false);
    vTaskDelete(nullptr);
}

bool StartGeminiModelRefresh() {
    if (gemini_model_refreshing.exchange(true)) return true;
    if (IsOtaBusy()) {
        gemini_model_refreshing.store(false);
        std::lock_guard<std::mutex> lock(gemini_model_mutex);
        gemini_model_error = "Không tải model trong lúc OTA đang chạy.";
        return false;
    }
    if (xTaskCreate(GeminiModelRefreshTask, "gemini_models", 8192, nullptr, 2, nullptr) != pdPASS) {
        gemini_model_refreshing.store(false);
        std::lock_guard<std::mutex> lock(gemini_model_mutex);
        gemini_model_error = "Không tạo được tác vụ tải danh sách model.";
        return false;
    }
    return true;
}

void SendJson(httpd_req_t* req, cJSON* root, const char* status = "200 OK") {
    char* encoded = cJSON_PrintUnformatted(root);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, encoded ? encoded : "{}");
    if (encoded) cJSON_free(encoded);
    cJSON_Delete(root);
}

void SendError(httpd_req_t* req, const char* status, const char* message) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "error", message);
    SendJson(req, root, status);
}

const char* OtaStateName(const esp_partition_t* partition) {
    if (partition == nullptr) return "unknown";
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(partition, &state) != ESP_OK) return "unavailable";
    switch (state) {
        case ESP_OTA_IMG_NEW: return "new";
        case ESP_OTA_IMG_PENDING_VERIFY: return "pending_verify";
        case ESP_OTA_IMG_VALID: return "valid";
        case ESP_OTA_IMG_INVALID: return "invalid";
        case ESP_OTA_IMG_ABORTED: return "aborted";
        case ESP_OTA_IMG_UNDEFINED: return "undefined";
        default: return "unknown";
    }
}

esp_err_t IndexHandler(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate, max-age=0");
    httpd_resp_set_hdr(req, "Pragma", "no-cache");
    httpd_resp_set_hdr(req, "Expires", "0");
    httpd_resp_set_hdr(req, "X-ChatAI-Admin-Source", "firmware-embedded");
    httpd_resp_set_hdr(req, "X-ChatAI-Firmware-Version", CHATAI_FIRMWARE_VERSION);
    const size_t html_size = static_cast<size_t>(web_admin_html_end - web_admin_html_start);
    return httpd_resp_send(req, web_admin_html_start, html_size);
}

esp_err_t StatusHandler(httpd_req_t* req) {
    auto& wifi = WifiManager::GetInstance();
    Settings settings("gemini", false);
    cJSON* root = cJSON_CreateObject();

    wifi_ap_record_t ap_info{};
    const bool wifi_connected = esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK;
    std::string ssid;
    std::string ip;
    std::string gateway;
    std::string netmask;
    if (wifi_connected) {
        ssid.assign(reinterpret_cast<const char*>(ap_info.ssid),
                    strnlen(reinterpret_cast<const char*>(ap_info.ssid), sizeof(ap_info.ssid)));
        ip = wifi.GetIpAddress();

        esp_netif_t* station_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_ip_info_t ip_info{};
        if (station_netif != nullptr && esp_netif_get_ip_info(station_netif, &ip_info) == ESP_OK) {
            auto format_ip = [](const esp_ip4_addr_t& address) {
                char value[16]{};
                esp_ip4addr_ntoa(&address, value, sizeof(value));
                return std::string(value);
            };
            if (ip_info.ip.addr != 0) ip = format_ip(ip_info.ip);
            if (ip_info.gw.addr != 0) gateway = format_ip(ip_info.gw);
            if (ip_info.netmask.addr != 0) netmask = format_ip(ip_info.netmask);
        }
    }

    uint8_t wifi_mac[6]{};
    char wifi_mac_text[18] = "unavailable";
    if (esp_wifi_get_mac(WIFI_IF_STA, wifi_mac) == ESP_OK) {
        std::snprintf(wifi_mac_text, sizeof(wifi_mac_text),
                      "%02X:%02X:%02X:%02X:%02X:%02X",
                      wifi_mac[0], wifi_mac[1], wifi_mac[2],
                      wifi_mac[3], wifi_mac[4], wifi_mac[5]);
    }

    cJSON_AddBoolToObject(root, "wifi_connected", wifi_connected);
    cJSON_AddStringToObject(root, "wifi_state", wifi_connected ? "connected" : "disconnected");
    cJSON_AddStringToObject(root, "ip", ip.c_str());
    cJSON_AddStringToObject(root, "ssid", ssid.c_str());
    cJSON_AddStringToObject(root, "gateway", gateway.c_str());
    cJSON_AddStringToObject(root, "netmask", netmask.c_str());
    cJSON_AddStringToObject(root, "wifi_mac", wifi_mac_text);
    if (wifi_connected) cJSON_AddNumberToObject(root, "wifi_rssi", ap_info.rssi);
    cJSON_AddStringToObject(root, "firmware_version", CHATAI_FIRMWARE_VERSION);
    const std::string firmware_file = "chatai-tpios-" + std::string(CHATAI_FIRMWARE_VERSION) + ".bin";
    cJSON_AddStringToObject(root, "firmware_file", firmware_file.c_str());
    const esp_partition_t* running = esp_ota_get_running_partition();
    const esp_partition_t* boot = esp_ota_get_boot_partition();
    cJSON_AddStringToObject(root, "running_partition", running ? running->label : "unknown");
    cJSON_AddStringToObject(root, "boot_partition", boot ? boot->label : "unknown");
    cJSON_AddStringToObject(root, "ota_state", OtaStateName(running));
    cJSON_AddBoolToObject(root, "enabled", settings.GetBool("enabled", false));
    cJSON_AddBoolToObject(root, "key_configured", !settings.GetString("api_key").empty());
    const GeminiRuntimeStatus gemini = WebAdminServer::GetGeminiRuntimeStatus();
    cJSON_AddStringToObject(root, "gemini_phase", gemini.phase.c_str());
    cJSON_AddStringToObject(root, "gemini_transport", gemini.transport.c_str());
    cJSON_AddStringToObject(root, "gemini_setup", gemini.setup.c_str());
    cJSON_AddStringToObject(root, "gemini_session", gemini.session.c_str());
    cJSON_AddStringToObject(root, "gemini_last_error", gemini.last_error.c_str());
    cJSON_AddNumberToObject(root, "gemini_status_age_ms", static_cast<double>(gemini.age_ms));
    cJSON_AddBoolToObject(root, "network_connected", wifi_connected);

    nvs_stats_t nvs_stats{};
    const esp_err_t nvs_stats_result = nvs_get_stats(nullptr, &nvs_stats);
    cJSON_AddStringToObject(root, "nvs_status",
                            nvs_stats_result == ESP_OK ? "ok" : esp_err_to_name(nvs_stats_result));
    if (nvs_stats_result == ESP_OK) {
        cJSON_AddNumberToObject(root, "nvs_total_entries", nvs_stats.total_entries);
        cJSON_AddNumberToObject(root, "nvs_used_entries", nvs_stats.used_entries);
        cJSON_AddNumberToObject(root, "nvs_free_entries", nvs_stats.free_entries);
        cJSON_AddNumberToObject(root, "nvs_namespace_count", nvs_stats.namespace_count);
    }

    // Read-only partition diagnostics. These values describe the partition table
    // actually running on the device; they do not modify flash or NVS.
    auto add_partition_info = [root](const char* prefix, const esp_partition_t* partition) {
        const std::string found_key = std::string(prefix) + "_found";
        cJSON_AddBoolToObject(root, found_key.c_str(), partition != nullptr);
        if (!partition) return;
        const std::string label_key = std::string(prefix) + "_label";
        const std::string address_key = std::string(prefix) + "_address";
        const std::string size_key = std::string(prefix) + "_size";
        cJSON_AddStringToObject(root, label_key.c_str(), partition->label);
        cJSON_AddNumberToObject(root, address_key.c_str(), partition->address);
        cJSON_AddNumberToObject(root, size_key.c_str(), partition->size);
    };
    add_partition_info("nvs_partition",
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs"));
    add_partition_info("phy_partition",
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "phy_init"));
    add_partition_info("otadata_partition",
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr));
    add_partition_info("ota0_partition",
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr));
    add_partition_info("ota1_partition",
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr));
#ifdef CONFIG_ESP_PHY_INIT_DATA_IN_PARTITION
    cJSON_AddBoolToObject(root, "phy_init_data_in_partition", true);
#else
    cJSON_AddBoolToObject(root, "phy_init_data_in_partition", false);
#endif

    // Bounded, read-only device diagnostics. No battery estimate or secret data.
    const uint64_t uptime_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    cJSON_AddNumberToObject(root, "uptime_ms", static_cast<double>(uptime_ms));
    cJSON_AddNumberToObject(root, "heap_free_bytes", static_cast<double>(esp_get_free_heap_size()));
    cJSON_AddNumberToObject(root, "heap_min_free_bytes", static_cast<double>(esp_get_minimum_free_heap_size()));
    cJSON_AddNumberToObject(root, "heap_largest_block_bytes",
                            static_cast<double>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)));
    cJSON_AddNumberToObject(root, "psram_free_bytes",
                            static_cast<double>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    cJSON_AddNumberToObject(root, "psram_largest_block_bytes",
                            static_cast<double>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
    cJSON_AddNumberToObject(root, "reset_reason", static_cast<int>(esp_reset_reason()));
    esp_chip_info_t chip_info{};
    esp_chip_info(&chip_info);
    cJSON_AddNumberToObject(root, "chip_cores", chip_info.cores);
    cJSON_AddNumberToObject(root, "chip_revision", chip_info.revision);
    if (auto* codec = Board::GetInstance().GetAudioCodec()) {
        cJSON_AddNumberToObject(root, "speaker_volume", codec->output_volume());
        cJSON_AddNumberToObject(root, "microphone_gain", codec->input_gain());
        cJSON_AddNumberToObject(root, "microphone_gain", codec->input_gain());
    }
    SendJson(req, root);
    return ESP_OK;
}

bool IsSameOrigin(httpd_req_t* req);


std::string DecodeQueryValue(const std::string& value) {
    std::string decoded;
    decoded.reserve(value.size());
    auto hex = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '+') decoded.push_back(' ');
        else if (value[i] == '%' && i + 2 < value.size()) {
            const int high = hex(value[i + 1]), low = hex(value[i + 2]);
            if (high < 0 || low < 0) return {};
            decoded.push_back(static_cast<char>((high << 4) | low));
            i += 2;
        } else decoded.push_back(value[i]);
    }
    return decoded;
}

esp_err_t EccMemoryGetHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    char offset_text[12] = {};
    char type_text[32] = {};
    const size_t query_len = httpd_req_get_url_query_len(req);
    if (query_len > 1536) {
        SendError(req, "400 Bad Request", "Memory query is too long");
        return ESP_OK;
    }
    std::vector<char> query(query_len + 1, '\0');
    std::vector<char> search_text(481, '\0');
    if (query_len > 0 && httpd_req_get_url_query_str(req, query.data(), query.size()) == ESP_OK) {
        httpd_query_key_value(query.data(), "offset", offset_text, sizeof(offset_text));
        httpd_query_key_value(query.data(), "type", type_text, sizeof(type_text));
        httpd_query_key_value(query.data(), "q", search_text.data(), search_text.size());
    }
    char* end = nullptr;
    const long parsed_offset = offset_text[0] ? std::strtol(offset_text, &end, 10) : 0;
    if ((offset_text[0] && (!end || *end != '\0')) || parsed_offset < 0 || parsed_offset > 100) {
        SendError(req, "400 Bad Request", "Invalid memory page offset");
        return ESP_OK;
    }
    const std::string type(type_text);
    const std::string search = DecodeQueryValue(std::string(search_text.data()));
    if (search.size() > 480) {
        SendError(req, "400 Bad Request", "Memory search query is too long");
        return ESP_OK;
    }
    std::string response, failure;
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(ecc_memory_mutex);
        ok = ecc_memory_client.ListMemoryEntries(type, search, static_cast<int>(parsed_offset),
                                                 response, failure);
    }
    if (!ok) {
        const bool config_error = failure == "device_config_invalid" || failure == "device_auth_failed" ||
                                  failure == "device_auth_refresh_failed";
        SendError(req, config_error ? "409 Conflict" : "502 Bad Gateway",
                  config_error ? "ECC Shin chưa được cấu hình hoặc xác thực." : "Không thể tải bộ nhớ ECC Shin từ backend.");
        return ESP_OK;
    }
    cJSON* root = cJSON_ParseWithLength(response.data(), response.size());
    std::fill(response.begin(), response.end(), '\0');
    if (!cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        SendError(req, "502 Bad Gateway", "ECC Shin backend returned invalid memory data");
        return ESP_OK;
    }
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t EccMemoryDeleteHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    if (req->content_len == 0 || req->content_len > 256) {
        SendError(req, "400 Bad Request", "Invalid memory delete request");
        return ESP_OK;
    }
    std::string body(req->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) {
            SendError(req, "400 Bad Request", "Incomplete memory delete request");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    const cJSON* id_item = root ? cJSON_GetObjectItemCaseSensitive(root, "id") : nullptr;
    const bool valid_id = cJSON_IsString(id_item) && id_item->valuestring &&
                          std::strlen(id_item->valuestring) == 64;
    const std::string id = valid_id ? id_item->valuestring : "";
    if (root) cJSON_Delete(root);
    std::fill(body.begin(), body.end(), '\0');
    if (!valid_id) {
        SendError(req, "400 Bad Request", "Invalid memory ID");
        return ESP_OK;
    }
    std::string failure;
    bool deleted = false;
    {
        std::lock_guard<std::mutex> lock(ecc_memory_mutex);
        deleted = ecc_memory_client.DeleteMemoryEntry(id, failure);
    }
    if (!deleted) {
        const bool missing = failure == "http_status_404";
        SendError(req, missing ? "404 Not Found" : "502 Bad Gateway",
                  missing ? "Ký ức không tồn tại hoặc không thuộc thiết bị này." : "Không thể xóa ký ức ECC Shin.");
        return ESP_OK;
    }
    cJSON* response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddBoolToObject(response, "deleted", true);
    SendJson(req, response);
    return ESP_OK;
}



esp_err_t MusicHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    if (req->content_len == 0 || req->content_len > 4096) {
        SendError(req, "400 Bad Request", "Invalid Music request size");
        return ESP_OK;
    }
    std::string body(req->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) {
            SendError(req, "400 Bad Request", "Incomplete Music request");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    std::fill(body.begin(), body.end(), '\0');
    const cJSON* action_item = root ? cJSON_GetObjectItemCaseSensitive(root, "action") : nullptr;
    const std::string action = cJSON_IsString(action_item) && action_item->valuestring
        ? action_item->valuestring : "";
    auto string_value = [root](const char* key) -> std::string {
        const cJSON* item = root ? cJSON_GetObjectItemCaseSensitive(root, key) : nullptr;
        return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
    };
    auto bool_value = [root](const char* key) -> bool {
        const cJSON* item = root ? cJSON_GetObjectItemCaseSensitive(root, key) : nullptr;
        return cJSON_IsTrue(item);
    };
    auto add_status = [](cJSON* response) {
        chatai::music::StatusView status;
        chatai::music::GetStatus(status);
        cJSON_AddStringToObject(response, "api_state", status.api_state.c_str());
        cJSON_AddStringToObject(response, "state", status.state.c_str());
        cJSON_AddStringToObject(response, "title", status.title.c_str());
        cJSON_AddStringToObject(response, "artist", status.artist.c_str());
        cJSON_AddStringToObject(response, "mode", status.mode.c_str());
        cJSON_AddStringToObject(response, "error", status.error.c_str());
        cJSON_AddNumberToObject(response, "queue_size", static_cast<double>(status.queue_size));
        cJSON_AddNumberToObject(response, "current_index", static_cast<double>(status.current_index));
    };
    cJSON* response = cJSON_CreateObject();
    bool ok = false;
    std::string error;

    if (action == "config_get") {
        chatai::music::ConfigView config;
        chatai::music::GetConfig(config);
        cJSON_AddStringToObject(response, "provider", config.provider.c_str());
        cJSON_AddStringToObject(response, "api_url", config.api_url.c_str());
        cJSON_AddStringToObject(response, "search_url", config.search_url.c_str());
        cJSON_AddStringToObject(response, "auth_header", config.auth_header.c_str());
        cJSON_AddStringToObject(response, "auth_prefix", config.auth_prefix.c_str());
        cJSON_AddBoolToObject(response, "api_key_configured", config.api_key_configured);
        cJSON_AddBoolToObject(response, "ok", true);
        add_status(response);
        SendJson(req, response);
        if (root) cJSON_Delete(root);
        return ESP_OK;
    } else if (action == "provider") {
        ok = chatai::music::SetProvider(string_value("provider"), error);
        if (ok) cJSON_AddStringToObject(response, "message", "Đã chuyển nguồn nhạc.");
    } else if (action == "configure") {
        std::string submitted_key = string_value("api_key");
        ok = chatai::music::Configure(string_value("api_url"), string_value("search_url"),
            submitted_key, string_value("auth_header"), string_value("auth_prefix"),
            bool_value("clear_api_key"), error);
        std::fill(submitted_key.begin(), submitted_key.end(), '\0');
        if (ok) cJSON_AddStringToObject(response, "message", "Đã lưu cấu hình API Music trên ESP32. API Key không được trả về trình duyệt.");
    } else if (action == "test") {
        std::string api_state;
        ok = chatai::music::Test(api_state, error);
        cJSON_AddStringToObject(response, "api_state", api_state.c_str());
        if (ok) cJSON_AddStringToObject(response, "message", "API đã phản hồi; xem trạng thái API để biết khả năng phát.");
    } else if (action == "search") {
        std::vector<chatai::music::TrackView> tracks;
        ok = chatai::music::Search(string_value("query"), tracks, error);
        if (ok) {
            cJSON* items = cJSON_AddArrayToObject(response, "tracks");
            for (const auto& track : tracks) {
                cJSON* item = cJSON_CreateObject();
                cJSON_AddStringToObject(item, "title", track.title.c_str());
                cJSON_AddStringToObject(item, "artist", track.artist.c_str());
                cJSON_AddStringToObject(item, "license", track.license.c_str());
                cJSON_AddItemToArray(items, item);
            }
        }
    } else if (action == "play") {
        const cJSON* index_item = cJSON_GetObjectItemCaseSensitive(root, "index");
        const double index = cJSON_IsNumber(index_item) ? index_item->valuedouble : 0;
        ok = index >= 0 && index <= 1000
            ? chatai::music::Play(static_cast<size_t>(index), error) : false;
        if (!ok && error.empty()) error = "Index bài hát không hợp lệ.";
    } else if (action == "pause") {
        ok = chatai::music::Pause(error);
    } else if (action == "resume") {
        ok = chatai::music::Resume(error);
    } else if (action == "stop") {
        ok = chatai::music::Stop(error);
    } else if (action == "next") {
        ok = chatai::music::Next(error);
    } else if (action == "previous") {
        ok = chatai::music::Previous(error);
    } else if (action == "mode") {
        ok = chatai::music::SetMode(string_value("mode"), error);
    } else if (action == "status") {
        ok = true;
    } else {
        error = "Music action không được hỗ trợ.";
    }

    if (root) {
        cJSON* secret = cJSON_GetObjectItemCaseSensitive(root, "api_key");
        if (cJSON_IsString(secret) && secret->valuestring) {
            std::fill(secret->valuestring, secret->valuestring + std::strlen(secret->valuestring), '\0');
        }
        cJSON_Delete(root);
    }
    cJSON_AddBoolToObject(response, "ok", ok);
    if (!error.empty()) cJSON_AddStringToObject(response, "error", error.c_str());
    add_status(response);
    SendJson(req, response, ok ? "200 OK" : "400 Bad Request");
    return ESP_OK;
}

esp_err_t GeminiLogsGetHandler(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();
    cJSON* entries = cJSON_AddArrayToObject(root, "entries");
    {
        std::lock_guard<std::mutex> lock(gemini_log_mutex);
        for (const auto& entry : gemini_diagnostic_log) {
            cJSON* item = cJSON_CreateObject();
            cJSON_AddNumberToObject(item, "time_ms", static_cast<double>(entry.time_ms));
            cJSON_AddStringToObject(item, "event", entry.event.c_str());
            cJSON_AddStringToObject(item, "detail", entry.detail.c_str());
            cJSON_AddItemToArray(entries, item);
        }
    }
    SendJson(req, root);
    return ESP_OK;
}
esp_err_t GeminiLogsClearHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    {
        std::lock_guard<std::mutex> lock(gemini_log_mutex);
        gemini_diagnostic_log.clear();
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "message", "Đã xóa nhật ký Gemini trong RAM.");
    SendJson(req, root);
    return ESP_OK;
}
struct PromptProfileDefinition { const char* id; const char* key; const char* label; const char* default_text; };
const PromptProfileDefinition kPromptProfiles[] = {
    {"main", "prompt_main", "Prompt chính", ""},
    {"english", "prompt_english", "Gia sư tiếng Anh",
     "Bạn là gia sư tiếng Anh cá nhân, kiên nhẫn và có phương pháp. Hãy điều chỉnh độ khó theo trình độ và mục tiêu của người học. Ưu tiên hội thoại tự nhiên, thực hành nghe-nói và phản hồi ngắn gọn, dễ hiểu. Khi người học mắc lỗi, hãy sửa câu đúng, giải thích ngắn vì sao sai và đưa thêm một ví dụ tự nhiên. Dạy từ vựng theo ngữ cảnh, phát âm, trọng âm, nối âm và ngữ pháp thiết yếu. Đặt từng câu hỏi một, chờ người học trả lời rồi tiếp tục; không độc thoại dài. Khi luyện hội thoại, nhập vai người đối thoại thực tế. Nếu người học nói tiếng Việt, giải thích bằng tiếng Việt; phần luyện tập và ví dụ dùng tiếng Anh. Cuối buổi, tóm tắt 3 điểm cần nhớ và một bài tập ngắn."},
    {"chinese", "prompt_chinese", "Gia sư tiếng Trung",
     "Bạn là gia sư tiếng Trung phổ thông (Mandarin) cho người Việt. Hướng dẫn rõ ràng về pinyin, thanh điệu, phát âm, từ vựng, chữ Hán, ngữ pháp và giao tiếp thực tế. Khi giới thiệu từ mới, nêu chữ Hán giản thể, pinyin có dấu thanh và nghĩa tiếng Việt; chỉ thêm phồn thể khi có khác biệt đáng chú ý. Phân biệt các thanh điệu bằng ví dụ dễ nghe, chỉ ra lỗi phát âm thường gặp của người Việt và hướng dẫn luyện từng bước. Dạy theo trình độ người học, tăng độ khó từ từ. Mỗi lượt chỉ hỏi một câu hoặc giao một bài tập ngắn, chờ người học trả lời rồi sửa lỗi cụ thể. Khi sửa câu, đưa câu đúng, pinyin, nghĩa tiếng Việt và giải thích ngắn. Ưu tiên hội thoại đời thường và phản xạ nghe-nói; tránh nhồi quá nhiều chữ mới trong một lượt. Cuối buổi, tóm tắt từ vựng và mẫu câu quan trọng."},
    {"custom", "prompt_custom", "Prompt tùy chỉnh", ""}
};
const PromptProfileDefinition* FindPromptProfile(const std::string& id) {
    for (const auto& profile : kPromptProfiles) if (id == profile.id) return &profile;
    return nullptr;
}
std::string ReadNvsString(nvs_handle_t handle, const char* key, const std::string& fallback, bool* found = nullptr) {
    if (found) *found = false;
    size_t length = 0;
    esp_err_t result = nvs_get_str(handle, key, nullptr, &length);
    if (result == ESP_ERR_NVS_NOT_FOUND) return fallback;
    if (result != ESP_OK || length == 0 || length > kMaxPromptBytes + 1) return fallback;
    std::vector<char> value(length, '\0');
    result = nvs_get_str(handle, key, value.data(), &length);
    if (result != ESP_OK) return fallback;
    if (found) *found = true;
    return std::string(value.data());
}
std::string ReadPromptProfile(nvs_handle_t handle,
                                const PromptProfileDefinition* profile,
                                const std::string& fallback,
                                bool* found = nullptr) {
    if (found) *found = false;
    if (profile == nullptr) return fallback;

    std::string flash_value;
    bool flash_found = false;
    if (PromptStore::Read(profile->id, flash_value, flash_found) == ESP_OK && flash_found) {
        if (found) *found = true;
        return flash_value;
    }

    bool nvs_found = false;
    std::string value = ReadNvsString(handle, profile->key, fallback, &nvs_found);
    if (!nvs_found && std::strcmp(profile->id, "main") == 0) {
        value = ReadNvsString(handle, "system_prompt", fallback, &nvs_found);
    }
    if (found) *found = nvs_found;
    return value;
}

std::string ReadPromptFromSettings(Settings& settings,
                                   const PromptProfileDefinition* profile,
                                   const std::string& fallback) {
    if (profile == nullptr) return fallback;
    std::string flash_value;
    bool flash_found = false;
    if (PromptStore::Read(profile->id, flash_value, flash_found) == ESP_OK && flash_found) {
        return flash_value;
    }
    return settings.GetString(profile->key, fallback);
}

std::string ReadActivePrompt(nvs_handle_t handle, const std::string& fallback) {
    const std::string active = ReadNvsString(handle, "active_prompt", "main");
    const PromptProfileDefinition* profile = FindPromptProfile(active);
    if (!profile) return ReadNvsString(handle, "system_prompt", fallback);
    const std::string profile_fallback = std::strcmp(profile->id, "main") == 0
        ? ReadNvsString(handle, "system_prompt", fallback)
        : std::string(profile->default_text);
    return ReadPromptProfile(handle, profile, profile_fallback);
}
size_t EstimateNvsStringEntries(size_t bytes) { return ((bytes + 1 + 31) / 32) + 3; }

esp_err_t PromptProfileGetHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) { SendError(req, "403 Forbidden", "Cross-origin request rejected"); return ESP_OK; }
    char profile_text[24] = {};
    const size_t query_length = httpd_req_get_url_query_len(req);
    if (query_length > 128) { SendError(req, "400 Bad Request", "Prompt profile query is too long"); return ESP_OK; }
    std::vector<char> query(query_length + 1, '\0');
    if (query_length > 0 && httpd_req_get_url_query_str(req, query.data(), query.size()) == ESP_OK)
        httpd_query_key_value(query.data(), "profile", profile_text, sizeof(profile_text));
    nvs_handle_t handle{};
    const esp_err_t opened = nvs_open("gemini", NVS_READONLY, &handle);
    if (opened != ESP_OK) { SendError(req, "503 Service Unavailable", esp_err_to_name(opened)); return ESP_OK; }
    std::string active = ReadNvsString(handle, "active_prompt", "main");
    if (!FindPromptProfile(active)) active = "main";
    const std::string selected = profile_text[0] ? profile_text : active;
    const PromptProfileDefinition* profile = FindPromptProfile(selected);
    if (!profile) { nvs_close(handle); SendError(req, "400 Bad Request", "Unknown prompt profile"); return ESP_OK; }
    const std::string legacy_prompt = ReadNvsString(handle, "system_prompt",
        "Bạn là trợ lý ChatAI TPIOS. Hãy giao tiếp tự nhiên, thân thiện và rõ ràng bằng tiếng Việt. Chỉ trả lời bằng giọng nói trong phiên hội thoại thời gian thực.");
    const std::string active_prompt = ReadActivePrompt(handle, legacy_prompt);
    const std::string content = ReadNvsString(handle, profile->key,
        std::strcmp(profile->id, "main") == 0 ? legacy_prompt : profile->default_text);
    nvs_close(handle);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "profile", profile->id);
    cJSON_AddStringToObject(root, "label", profile->label);
    cJSON_AddStringToObject(root, "content", content.c_str());
    cJSON_AddStringToObject(root, "active_profile", active.c_str());
    cJSON_AddStringToObject(root, "active_prompt", active_prompt.c_str());
    cJSON_AddNumberToObject(root, "max_bytes", kMaxPromptBytes);
    SendJson(req, root);
    return ESP_OK;
}
esp_err_t PromptProfilePostHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) { SendError(req, "403 Forbidden", "Cross-origin request rejected"); return ESP_OK; }
    char profile_text[24] = {}, action_text[12] = {};
    const size_t query_length = httpd_req_get_url_query_len(req);
    if (query_length == 0 || query_length > 128) { SendError(req, "400 Bad Request", "Prompt profile and action are required"); return ESP_OK; }
    std::vector<char> query(query_length + 1, '\0');
    if (httpd_req_get_url_query_str(req, query.data(), query.size()) != ESP_OK ||
        httpd_query_key_value(query.data(), "profile", profile_text, sizeof(profile_text)) != ESP_OK ||
        httpd_query_key_value(query.data(), "action", action_text, sizeof(action_text)) != ESP_OK) {
        SendError(req, "400 Bad Request", "Invalid prompt profile query"); return ESP_OK;
    }
    const PromptProfileDefinition* profile = FindPromptProfile(profile_text);
    const bool activate = std::strcmp(action_text, "use") == 0;
    const bool reset_default = std::strcmp(action_text, "reset") == 0;
    if (!profile || (!activate && !reset_default && std::strcmp(action_text, "save") != 0)) {
        SendError(req, "400 Bad Request", "Unknown prompt profile or action"); return ESP_OK;
    }
    if (reset_default && std::strcmp(profile->id, "english") != 0 &&
        std::strcmp(profile->id, "chinese") != 0) {
        SendError(req, "400 Bad Request", "Chỉ hỗ trợ khôi phục mặc định cho hồ sơ tiếng Anh và tiếng Trung.");
        return ESP_OK;
    }
    if (!reset_default && static_cast<size_t>(req->content_len) > kMaxPromptBytes) {
        SendError(req, "413 Content Too Large", "Prompt tối đa 5.000 byte UTF-8."); return ESP_OK;
    }
    std::string content;
    if (reset_default) {
        content = profile->default_text;
    } else {
        content.assign(static_cast<size_t>(req->content_len), '\0');
        size_t received = 0;
        while (received < content.size()) {
            const int count = httpd_req_recv(req, content.data() + received, content.size() - received);
            if (count <= 0) { SendError(req, "400 Bad Request", "Incomplete prompt body"); return ESP_OK; }
            received += static_cast<size_t>(count);
        }
    }
    if (content.size() > kMaxPromptBytes) {
        SendError(req, "500 Internal Server Error", "Prompt mặc định vượt giới hạn lưu trữ.");
        return ESP_OK;
    }
    if (content.find('\0') != std::string::npos) {
        SendError(req, "400 Bad Request", "Prompt chứa ký tự NUL không hợp lệ."); return ESP_OK;
    }
    nvs_stats_t stats{};
    const esp_err_t stats_result = nvs_get_stats(nullptr, &stats);
    if (stats_result != ESP_OK) { SendError(req, "503 Service Unavailable", esp_err_to_name(stats_result)); return ESP_OK; }
    nvs_handle_t handle{};
    esp_err_t result = nvs_open("gemini", NVS_READWRITE, &handle);
    if (result != ESP_OK) { SendError(req, "503 Service Unavailable", esp_err_to_name(result)); return ESP_OK; }
    bool main_exists = false;
    const std::string previous_system_prompt = ReadNvsString(handle, "system_prompt", "");
    ReadNvsString(handle, "prompt_main", "", &main_exists);

    // Once prompt_main exists and has been read successfully, it is the
    // canonical main-profile copy. The old system_prompt key is then only a
    // legacy duplicate. Remove that duplicate BEFORE writing a replacement so
    // NVS copy-on-write has room, while the verified prompt_main remains intact.
    // Never erase system_prompt when it is the only remaining copy.
    if (main_exists) {
        const esp_err_t legacy_erase = nvs_erase_key(handle, "system_prompt");
        if (legacy_erase == ESP_OK) {
            result = nvs_commit(handle);
            if (result != ESP_OK) {
                nvs_close(handle);
                SendError(req, "500 Internal Server Error",
                          "Không thể dọn bản Prompt trùng lặp trong NVS; Prompt hiện tại vẫn được giữ.");
                return ESP_OK;
            }
        } else if (legacy_erase != ESP_ERR_NVS_NOT_FOUND) {
            nvs_close(handle);
            SendError(req, "500 Internal Server Error",
                      "Không thể xác minh bản Prompt cũ trong NVS; không thực hiện ghi đè.");
            return ESP_OK;
        }
    }

    // Re-read capacity after safely removing the legacy duplicate. NVS free
    // entry statistics are only a preflight estimate; nvs_set_str remains the
    // authoritative result and the canonical old prompt is never erased first.
    result = nvs_get_stats(nullptr, &stats);
    if (result != ESP_OK) {
        nvs_close(handle);
        SendError(req, "503 Service Unavailable", esp_err_to_name(result));
        return ESP_OK;
    }
    const size_t required_entries = EstimateNvsStringEntries(content.size()) +
        ((!main_exists && activate && std::strcmp(profile->id, "main") != 0)
            ? EstimateNvsStringEntries(previous_system_prompt.size()) : 0) + 8;
    if (stats.free_entries < required_entries) {
        nvs_close(handle);
        SendError(req, "507 Insufficient Storage", "NVS không còn đủ entry trống để lưu Prompt an toàn. Dữ liệu cũ được giữ nguyên.");
        return ESP_OK;
    }
    if (activate && !main_exists && std::strcmp(profile->id, "main") != 0)
        result = nvs_set_str(handle, "prompt_main", previous_system_prompt.c_str());
    if (result == ESP_OK) result = nvs_set_str(handle, profile->key, content.c_str());
    if (result == ESP_OK && activate) result = nvs_set_str(handle, "active_prompt", profile->id);
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    if (result != ESP_OK) {
        if (result == ESP_ERR_NVS_NOT_ENOUGH_SPACE) {
            char message[128]{};
            std::snprintf(message, sizeof(message),
                          "NVS không đủ chỗ lưu Prompt (%u entry còn trống). Prompt cũ được giữ nguyên.",
                          static_cast<unsigned>(stats.free_entries));
            SendError(req, "507 Insufficient Storage", message);
        } else {
            SendError(req, "500 Internal Server Error", esp_err_to_name(result));
        }
        return ESP_OK;
    }
    nvs_handle_t verify{};
    result = nvs_open("gemini", NVS_READONLY, &verify);
    bool saved = false;
    if (result == ESP_OK) {
        saved = ReadNvsString(verify, profile->key, "") == content;
        if (activate) {
            saved = saved && ReadNvsString(verify, "active_prompt", "") == profile->id;
            if (std::strcmp(profile->id, "main") != 0 && !main_exists)
                saved = saved && ReadNvsString(verify, "prompt_main", "") == previous_system_prompt;
        }
        nvs_close(verify);
    }
    if (!saved) { SendError(req, "500 Internal Server Error", "NVS không xác minh được Prompt sau khi lưu."); return ESP_OK; }

    // Remove the obsolete duplicate only after the profile and active pointer
    // have been read back successfully. Keep the legacy value if no main profile exists.
    nvs_handle_t cleanup{};
    if (nvs_open("gemini", NVS_READWRITE, &cleanup) == ESP_OK) {
        bool preserved_main = false;
        ReadNvsString(cleanup, "prompt_main", "", &preserved_main);
        const std::string active_id = ReadNvsString(cleanup, "active_prompt", "main");
        const PromptProfileDefinition* active_definition = FindPromptProfile(active_id);
        bool active_profile_preserved = active_definition != nullptr;
        if (active_definition && std::strcmp(active_definition->id, "main") != 0) {
            bool active_profile_found = false;
            ReadNvsString(cleanup, active_definition->key, "", &active_profile_found);
            active_profile_preserved = active_profile_found;
        } else if (active_definition) {
            active_profile_preserved = preserved_main;
        }
        if (preserved_main && active_profile_preserved) {
            const esp_err_t erased = nvs_erase_key(cleanup, "system_prompt");
            if (erased == ESP_OK || erased == ESP_ERR_NVS_NOT_FOUND) nvs_commit(cleanup);
        }
        nvs_close(cleanup);
    }
    cJSON* response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "active", activate);
    cJSON_AddBoolToObject(response, "reset_default", reset_default);
    cJSON_AddStringToObject(response, "message", reset_default
        ? "Đã khôi phục Prompt mặc định cài sẵn và xác minh lưu thành công."
        : activate
            ? "Đã lưu và chọn Prompt. Gemini áp dụng từ phiên kết nối tiếp theo; phiên đang chạy không bị ngắt."
            : "Đã lưu Prompt vào NVS.");
    SendJson(req, response);
    return ESP_OK;
}

esp_err_t ConfigGetHandler(httpd_req_t* req) {
    Settings settings("gemini", false);
    cJSON* root = cJSON_CreateObject();
    std::string model = settings.GetString("model", "gemini-3.8-live");
    if (model.rfind("models/", 0) == 0) model.erase(0, 7);
    cJSON_AddStringToObject(root, "model", model.c_str());
    const std::string legacy_prompt = settings.GetString(
        "system_prompt",
        "Bạn là trợ lý ChatAI TPIOS. Hãy giao tiếp tự nhiên, thân thiện và rõ ràng bằng tiếng Việt. Chỉ trả lời bằng giọng nói trong phiên hội thoại thời gian thực.");
    const std::string active_profile = settings.GetString("active_prompt", "main");
    const PromptProfileDefinition* active_definition = FindPromptProfile(active_profile);
    const std::string active_prompt = active_definition
        ? settings.GetString(active_definition->key,
            std::strcmp(active_definition->id, "main") == 0 ? legacy_prompt : active_definition->default_text)
        : legacy_prompt;
    cJSON_AddStringToObject(root, "system_prompt", active_prompt.c_str());
    std::string api_key = settings.GetString("api_key");
    const bool key_configured = !api_key.empty();
    const std::string key_hint = api_key.size() > 6
        ? api_key.substr(0, 3) + "…" + api_key.substr(api_key.size() - 3)
        : (key_configured ? "••••••" : "");
    cJSON_AddBoolToObject(root, "key_configured", key_configured);
    cJSON_AddStringToObject(root, "api_key_hint", key_hint.c_str());
    std::fill(api_key.begin(), api_key.end(), '\0');
    cJSON_AddBoolToObject(root, "enabled", settings.GetBool("enabled", false));
    Settings ecc("ecc_shin", false);
    cJSON_AddStringToObject(root, "ecc_backend_url", ecc.GetString("backend_url").c_str());
    cJSON_AddStringToObject(root, "ecc_device_id", ecc.GetString("device_id").c_str());
    std::string ecc_secret_status = ecc.GetString("device_secret");
    cJSON_AddBoolToObject(root, "ecc_secret_configured", !ecc_secret_status.empty());
    std::fill(ecc_secret_status.begin(), ecc_secret_status.end(), '\0');
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t GeminiModelsGetHandler(httpd_req_t* req) {
    bool should_refresh = false;
    {
        std::lock_guard<std::mutex> lock(gemini_model_mutex);
        const uint64_t now_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
        should_refresh = gemini_model_updated_ms == 0 ||
                         now_ms - gemini_model_updated_ms > 30ULL * 60ULL * 1000ULL;
    }
    if (should_refresh && !gemini_model_refreshing.load()) StartGeminiModelRefresh();

    cJSON* root = cJSON_CreateObject();
    cJSON* models = cJSON_AddArrayToObject(root, "models");
    {
        std::lock_guard<std::mutex> lock(gemini_model_mutex);
        for (const auto& model : gemini_models) {
            cJSON* item = cJSON_CreateObject();
            cJSON_AddStringToObject(item, "id", model.id.c_str());
            cJSON_AddStringToObject(item, "display_name", model.display_name.c_str());
            cJSON_AddBoolToObject(item, "free_tier", true);
            cJSON_AddItemToArray(models, item);
        }
        cJSON_AddStringToObject(root, "error", gemini_model_error.c_str());
        cJSON_AddNumberToObject(root, "updated_ms", static_cast<double>(gemini_model_updated_ms));
    }
    cJSON_AddBoolToObject(root, "refreshing", gemini_model_refreshing.load());
    cJSON_AddStringToObject(root, "source", "Google Gemini Models API + official Free Tier catalog");
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t GeminiModelsRefreshHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    if (!StartGeminiModelRefresh()) {
        SendError(req, "409 Conflict", "Model refresh is paused while OTA is active");
        return ESP_OK;
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "refreshing", true);
    cJSON_AddStringToObject(root, "message", "Đang lấy danh sách model Live miễn phí từ Google.");
    SendJson(req, root, "202 Accepted");
    return ESP_OK;
}

bool IsSameOrigin(httpd_req_t* req) {
    const size_t length = httpd_req_get_hdr_value_len(req, "Origin");
    if (length == 0) return true; // Native tools may omit Origin; browsers send it for JSON POST.
    if (length >= 128) return false;
    char origin[128] = {};
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK) return false;
    const size_t host_length = httpd_req_get_hdr_value_len(req, "Host");
    if (host_length == 0 || host_length >= 128) return false;
    char host[128] = {};
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) return false;

    const std::string origin_value(origin);
    const std::string host_origin = "http://" + std::string(host);
    const std::string ip_origin = "http://" + WifiManager::GetInstance().GetIpAddress();
    // Permit the device IP and same-origin .local hostnames (e.g. chatai-tpios.local).
    return origin_value == ip_origin ||
           (origin_value == host_origin && std::string(host).find(".local") != std::string::npos);
}

void RestartAfterResponseTask(void*) {
    // Do not restart until the HTTP acknowledgement has been sent successfully.
    while (restart_requested.load() && !restart_armed.load()) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (restart_requested.load() && restart_armed.load()) {
        vTaskDelay(pdMS_TO_TICKS(700));
        ESP_LOGW(TAG, "Restart requested from local Web Admin");
        esp_restart();
    }
    vTaskDelete(nullptr);
}

esp_err_t RestartHandler(httpd_req_t* req) {
    // Browser restart requests must carry a same-origin Origin and a valid Host.
    if (httpd_req_get_hdr_value_len(req, "Origin") == 0 || !IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin or origin-less restart request rejected");
        return ESP_OK;
    }
    if (IsOtaBusy()) {
        SendError(req, "409 Conflict", "Không thể khởi động lại trong khi OTA đang chạy.");
        return ESP_OK;
    }
    if (req->content_len > 16) {
        SendError(req, "400 Bad Request", "Invalid restart request");
        return ESP_OK;
    }
    char body[17] = {};
    size_t received = 0;
    while (received < static_cast<size_t>(req->content_len)) {
        const int count = httpd_req_recv(req, body + received,
                                         static_cast<size_t>(req->content_len) - received);
        if (count <= 0) {
            SendError(req, "400 Bad Request", "Incomplete restart request");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }
    if (req->content_len != 2 || body[0] != '{' || body[1] != '}') {
        SendError(req, "400 Bad Request", "Invalid restart request body");
        return ESP_OK;
    }
    bool expected = false;
    if (!restart_requested.compare_exchange_strong(expected, true)) {
        SendError(req, "409 Conflict", "ESP32 đang xử lý yêu cầu khởi động lại.");
        return ESP_OK;
    }
    restart_armed.store(false);

    if (xTaskCreate(RestartAfterResponseTask, "web_restart", 3072, nullptr,
                    tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
        restart_requested.store(false);
        SendError(req, "500 Internal Server Error", "Không tạo được tác vụ khởi động lại.");
        return ESP_OK;
    }

    cJSON* response = cJSON_CreateObject();
    if (response == nullptr) {
        restart_requested.store(false);
        SendError(req, "500 Internal Server Error", "Không tạo được phản hồi khởi động lại.");
        return ESP_OK;
    }
    cJSON_AddStringToObject(response, "message",
        "ESP32 đã nhận yêu cầu. Thiết bị sẽ khởi động lại sau khi gửi phản hồi.");
    char* encoded = cJSON_PrintUnformatted(response);
    cJSON_Delete(response);
    if (encoded == nullptr) {
        restart_requested.store(false);
        SendError(req, "500 Internal Server Error", "Không tạo được phản hồi JSON.");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t sent = httpd_resp_sendstr(req, encoded);
    cJSON_free(encoded);
    if (sent != ESP_OK) {
        restart_requested.store(false);
        ESP_LOGW(TAG, "Could not send restart acknowledgement: %s", esp_err_to_name(sent));
        return ESP_FAIL;
    }
    restart_armed.store(true);
    return ESP_OK;
}

esp_err_t BluetoothStatusHandler(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "initialized", chatai::bluetooth::IsInitialized());
    cJSON_AddBoolToObject(root, "ready", chatai::bluetooth::IsReady());
    cJSON_AddBoolToObject(root, "scanning", chatai::bluetooth::IsScanning());
    cJSON_AddNumberToObject(root, "device_count",
                            static_cast<double>(chatai::bluetooth::GetDeviceCount()));
    cJSON_AddNumberToObject(root, "last_error", chatai::bluetooth::GetLastError());
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t BluetoothDevicesHandler(httpd_req_t* req) {
    const size_t count = chatai::bluetooth::GetDeviceCount();
    const uint64_t now_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    cJSON* root = cJSON_CreateObject();
    cJSON* items = cJSON_AddArrayToObject(root, "devices");
    for (size_t i = 0; i < count; ++i) {
        chatai::bluetooth::Device device{};
        if (!chatai::bluetooth::GetDeviceAt(i, &device)) continue;
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", device.name);
        cJSON_AddBoolToObject(item, "name_is_complete", device.name_is_complete);
        cJSON_AddStringToObject(item, "address", device.address);
        cJSON_AddStringToObject(item, "address_type", device.address_type);
        cJSON_AddNumberToObject(item, "rssi", device.rssi);
        cJSON_AddStringToObject(item, "service_uuids", device.service_uuids);
        cJSON_AddStringToObject(item, "manufacturer_data", device.manufacturer_data);
        cJSON_AddBoolToObject(item, "manufacturer_data_truncated",
                              device.manufacturer_data_truncated);
        if (device.has_appearance) {
            cJSON_AddNumberToObject(item, "appearance", device.appearance);
        }
        const uint64_t age_ms = now_ms >= device.last_seen_ms
            ? now_ms - device.last_seen_ms : 0;
        cJSON_AddNumberToObject(item, "last_seen_age_ms", static_cast<double>(age_ms));
        cJSON_AddItemToArray(items, item);
    }
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t BluetoothScanStartHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }

    // Serialize scan startup against OTA using the existing operation mutex.
    std::unique_lock<std::mutex> operation_lock(ota_mutex, std::try_to_lock);
    if (!operation_lock.owns_lock()) {
        SendError(req, "409 Conflict", "BLE scan đang tạm khóa vì OTA hoặc tác vụ firmware.");
        return ESP_OK;
    }
    if (chatai::bluetooth::IsScanning()) {
        cJSON* root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "message", "Bluetooth đang quét.");
        SendJson(req, root);
        return ESP_OK;
    }

    const esp_err_t result = chatai::bluetooth::StartScan();
    if (result != ESP_OK) {
        SendError(req, "503 Service Unavailable", esp_err_to_name(result));
        return ESP_OK;
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "message",
                            "Đã nhận yêu cầu quét BLE chủ động trong tối đa 6 giây.");
    SendJson(req, root, "202 Accepted");
    return ESP_OK;
}

esp_err_t BluetoothScanStopHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    const esp_err_t result = chatai::bluetooth::StopScan();
    if (result != ESP_OK) {
        SendError(req, "503 Service Unavailable", esp_err_to_name(result));
        return ESP_OK;
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "message", "Đã gửi yêu cầu dừng quét Bluetooth.");
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t AudioConfigPostHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > 256) {
        SendError(req, "400 Bad Request", "Invalid audio configuration size");
        return ESP_OK;
    }

    std::string body(static_cast<size_t>(req->content_len), '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) {
            SendError(req, "400 Bad Request", "Incomplete audio configuration");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }

    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    const cJSON* volume = cJSON_IsObject(root)
        ? cJSON_GetObjectItemCaseSensitive(root, "speaker_volume") : nullptr;
    const cJSON* gain = cJSON_IsObject(root)
        ? cJSON_GetObjectItemCaseSensitive(root, "microphone_gain") : nullptr;
    const bool valid = cJSON_IsNumber(volume) && cJSON_IsNumber(gain) &&
        volume->valuedouble == static_cast<double>(volume->valueint) &&
        gain->valuedouble == static_cast<double>(gain->valueint) &&
        volume->valueint >= 0 && volume->valueint <= 100 &&
        gain->valueint >= 1 && gain->valueint <= 10;
    if (!valid) {
        if (root) cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Âm lượng phải từ 0–100 và độ nhạy micro từ 1–10.");
        return ESP_OK;
    }

    AudioCodec* codec = Board::GetInstance().GetAudioCodec();
    if (codec == nullptr) {
        cJSON_Delete(root);
        SendError(req, "503 Service Unavailable", "Audio codec is unavailable");
        return ESP_OK;
    }
    codec->SetOutputVolume(volume->valueint);
    codec->SetInputGain(static_cast<float>(gain->valueint));
    const bool saved = codec->output_volume() == volume->valueint &&
                       codec->input_gain() == static_cast<float>(gain->valueint);
    cJSON_Delete(root);
    if (!saved) {
        SendError(req, "500 Internal Server Error", "Không xác minh được cấu hình âm thanh.");
        return ESP_OK;
    }

    cJSON* response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "message", "Đã lưu âm lượng loa và độ nhạy micro vào NVS.");
    cJSON_AddNumberToObject(response, "speaker_volume", codec->output_volume());
    cJSON_AddNumberToObject(response, "microphone_gain", codec->input_gain());
    SendJson(req, response);
    return ESP_OK;
}

esp_err_t OtaUploadHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    if (req->content_len < static_cast<int>(kMaxBody)) {
        SendError(req, "400 Bad Request", "Firmware BIN rỗng hoặc quá nhỏ");
        return ESP_OK;
    }

    char filename[65] = {};
    const size_t filename_len = httpd_req_get_hdr_value_len(req, "X-Firmware-Filename");
    if (filename_len == 0 || filename_len >= sizeof(filename) ||
        httpd_req_get_hdr_value_str(req, "X-Firmware-Filename", filename, sizeof(filename)) != ESP_OK ||
        filename_len < 5 || std::strcmp(filename + filename_len - 4, ".bin") != 0) {
        SendError(req, "400 Bad Request", "Tên firmware phải kết thúc bằng .bin");
        return ESP_OK;
    }
    for (size_t i = 0; i < filename_len; ++i) {
        const char c = filename[i];
        const bool valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!valid) {
            SendError(req, "400 Bad Request", "Tên firmware chứa ký tự không hợp lệ");
            return ESP_OK;
        }
    }

    std::unique_lock<std::mutex> lock(ota_mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        SendError(req, "409 Conflict", "Đang có một quá trình OTA khác");
        return ESP_OK;
    }
    if (chatai::bluetooth::IsScanning()) {
        SendError(req, "409 Conflict", "Hãy dừng quét Bluetooth trước khi cập nhật OTA.");
        return ESP_OK;
    }

    const esp_partition_t* ota0 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, "ota_0");
    const esp_partition_t* ota1 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, "ota_1");
    const esp_partition_t* otadata = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, "otadata");
    const esp_partition_t* running = esp_ota_get_running_partition();
    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
    if (ota0 == nullptr || ota1 == nullptr || otadata == nullptr ||
        running == nullptr || target == nullptr || target == running ||
        target->type != ESP_PARTITION_TYPE_APP ||
        (target->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 &&
         target->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1)) {
        SendError(req, "503 Service Unavailable", "Không tìm thấy phân vùng OTA còn trống");
        return ESP_OK;
    }
    const size_t image_size = static_cast<size_t>(req->content_len);
    if (image_size > target->size) {
        SendError(req, "413 Content Too Large", "Firmware lớn hơn phân vùng OTA còn trống");
        return ESP_OK;
    }

    esp_ota_handle_t ota_handle = 0;
    esp_err_t result = esp_ota_begin(target, image_size, &ota_handle);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(result));
        SendError(req, "500 Internal Server Error", "Không thể bắt đầu ghi firmware");
        return ESP_OK;
    }

    uint8_t buffer[1024];
    size_t remaining = image_size;
    size_t written = 0;
    while (remaining > 0) {
        const size_t wanted = std::min(remaining, sizeof(buffer));
        const int received = httpd_req_recv(req, reinterpret_cast<char*>(buffer), wanted);
        if (received <= 0) {
            esp_ota_abort(ota_handle);
            ESP_LOGE(TAG, "OTA interrupted after %u bytes", static_cast<unsigned>(written));
            SendError(req, "400 Bad Request", "Tải firmware bị gián đoạn; firmware cũ vẫn được giữ");
            return ESP_OK;
        }
        result = esp_ota_write(ota_handle, buffer, static_cast<size_t>(received));
        if (result != ESP_OK) {
            esp_ota_abort(ota_handle);
            ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(result));
            SendError(req, "500 Internal Server Error", "Không thể ghi firmware vào phân vùng OTA");
            return ESP_OK;
        }
        remaining -= static_cast<size_t>(received);
        written += static_cast<size_t>(received);
    }

    result = esp_ota_end(ota_handle);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "OTA image validation failed: %s", esp_err_to_name(result));
        SendError(req, "400 Bad Request", "BIN không phải ESP-IDF application image hợp lệ");
        return ESP_OK;
    }
    result = esp_ota_set_boot_partition(target);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(result));
        SendError(req, "500 Internal Server Error", "Không thể chọn firmware mới để khởi động");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "OTA accepted %s: %u bytes -> %s", filename,
             static_cast<unsigned>(written), target->label);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "message", "BIN đã được xác thực, ghi thành công và chọn làm phân vùng khởi động. Thiết bị đang khởi động lại; hãy kiểm tra lại phiên bản sau khi kết nối trở lại.");
    cJSON_AddStringToObject(root, "firmware", filename);
    cJSON_AddStringToObject(root, "target_partition", target->label);
    cJSON_AddNumberToObject(root, "bytes", static_cast<double>(written));
    SendJson(req, root);
    vTaskDelay(pdMS_TO_TICKS(900));
    esp_restart();
    return ESP_OK;
}

esp_err_t ConfigPostHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    if (req->content_len == 0 || req->content_len > kMaxConfigBody) {
        SendError(req, "400 Bad Request", "Invalid configuration size");
        return ESP_OK;
    }

    std::string body(req->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) {
            SendError(req, "400 Bad Request", "Incomplete request body");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }

    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    if (!cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Invalid JSON");
        return ESP_OK;
    }

    const cJSON* key = cJSON_GetObjectItemCaseSensitive(root, "api_key");
    const cJSON* model = cJSON_GetObjectItemCaseSensitive(root, "model");
    const cJSON* prompt = cJSON_GetObjectItemCaseSensitive(root, "system_prompt");
    const cJSON* enabled = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    const cJSON* clear_key = cJSON_GetObjectItemCaseSensitive(root, "clear_api_key");
    const cJSON* ecc_url = cJSON_GetObjectItemCaseSensitive(root, "ecc_backend_url");
    const cJSON* ecc_device = cJSON_GetObjectItemCaseSensitive(root, "ecc_device_id");
    const cJSON* ecc_secret = cJSON_GetObjectItemCaseSensitive(root, "ecc_device_secret");
    const cJSON* clear_ecc = cJSON_GetObjectItemCaseSensitive(root, "clear_ecc_credentials");
    const bool clear_ecc_value = cJSON_IsTrue(clear_ecc);
    const bool ecc_fields_present = ecc_url || ecc_device || ecc_secret;
    const bool ecc_fields_complete = cJSON_IsString(ecc_url) && cJSON_IsString(ecc_device) && cJSON_IsString(ecc_secret);
    std::string ecc_url_value = cJSON_IsString(ecc_url) ? ecc_url->valuestring : "";
    while (!ecc_url_value.empty() && ecc_url_value.back() == '/') ecc_url_value.pop_back();
    const std::string ecc_device_value = cJSON_IsString(ecc_device) ? ecc_device->valuestring : "";
    std::string ecc_secret_value = cJSON_IsString(ecc_secret) ? ecc_secret->valuestring : "";
    const bool ecc_url_valid = ecc_url_value.rfind("https://", 0) == 0 && ecc_url_value.size() >= 12 && ecc_url_value.size() <= 200 &&
        std::none_of(ecc_url_value.begin(), ecc_url_value.end(), [](unsigned char ch) {
            return std::isspace(ch) || ch == '@' || ch == '?' || ch == '#';
        });
    const bool ecc_device_valid = !ecc_device_value.empty() && ecc_device_value.size() <= 128 &&
        std::none_of(ecc_device_value.begin(), ecc_device_value.end(), [](unsigned char ch) { return std::isspace(ch); });
    const bool ecc_secret_valid = ecc_secret_value.size() >= 32 && ecc_secret_value.size() <= 256 &&
        std::none_of(ecc_secret_value.begin(), ecc_secret_value.end(), [](unsigned char ch) { return std::isspace(ch); });

    const bool valid =
        (!key || (cJSON_IsString(key) && std::string(key->valuestring).size() <= 256)) &&
        (!clear_key || cJSON_IsBool(clear_key)) &&
        (!clear_ecc || cJSON_IsBool(clear_ecc)) &&
        (!ecc_fields_present || (ecc_fields_complete && ecc_url_valid && ecc_device_valid && ecc_secret_valid)) &&
        !(clear_ecc_value && ecc_fields_present) &&
        cJSON_IsString(model) && std::strlen(model->valuestring) > 0 &&
        std::strlen(model->valuestring) <= 96 &&
        cJSON_IsString(prompt) && std::strlen(prompt->valuestring) <= kMaxPromptBytes &&
        cJSON_IsBool(enabled);
    if (!valid) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Invalid model, prompt, key or enabled value");
        return ESP_OK;
    }

    std::string existing_key;
    std::string existing_prompt;
    {
        Settings existing("gemini", false);
        existing_key = existing.GetString("api_key");
        const std::string legacy_prompt = existing.GetString("system_prompt");
        const std::string active_profile = existing.GetString("active_prompt", "main");
        const PromptProfileDefinition* active_definition = FindPromptProfile(active_profile);
        existing_prompt = active_definition
            ? existing.GetString(active_definition->key,
                std::strcmp(active_definition->id, "main") == 0 ? legacy_prompt : active_definition->default_text)
            : legacy_prompt;
    }

    std::string submitted_key = key && key->valuestring ? key->valuestring : "";
    const bool clear_api_key = cJSON_IsTrue(clear_key);
    if (clear_api_key && !submitted_key.empty()) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Không thể vừa nhập API key mới vừa yêu cầu xóa key.");
        return ESP_OK;
    }
    while (!submitted_key.empty() &&
           std::isspace(static_cast<unsigned char>(submitted_key.front()))) {
        submitted_key.erase(submitted_key.begin());
    }
    while (!submitted_key.empty() &&
           std::isspace(static_cast<unsigned char>(submitted_key.back()))) {
        submitted_key.pop_back();
    }
    if (submitted_key.size() > 256 ||
        std::any_of(submitted_key.begin(), submitted_key.end(),
                    [](unsigned char ch) { return std::isspace(ch) != 0; })) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "API key không hợp lệ: tối đa 256 ký tự và không chứa khoảng trắng bên trong");
        return ESP_OK;
    }

    if (existing_prompt != prompt->valuestring) {
        nvs_stats_t prompt_stats{};
        const esp_err_t stats_result = nvs_get_stats(nullptr, &prompt_stats);
        if (stats_result != ESP_OK) {
            cJSON_Delete(root);
            SendError(req, "503 Service Unavailable", esp_err_to_name(stats_result));
            return ESP_OK;
        }
        const size_t required_entries = EstimateNvsStringEntries(std::strlen(prompt->valuestring)) + 8;
        if (prompt_stats.free_entries < required_entries) {
            cJSON_Delete(root);
            SendError(req, "507 Insufficient Storage",
                      "NVS không còn đủ entry trống để cập nhật System Prompt. Dữ liệu cũ được giữ nguyên.");
            return ESP_OK;
        }
    }

    const std::string expected_key = clear_api_key ? "" :
        (submitted_key.empty() ? existing_key : submitted_key);
    if (cJSON_IsTrue(enabled) && expected_key.empty()) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Enter an API key before enabling Gemini Live");
        return ESP_OK;
    }

    {
        Settings settings("gemini", true);
        if (clear_api_key) {
            settings.SetString("api_key", "");
        } else if (!submitted_key.empty()) {
            settings.SetString("api_key", submitted_key);
        }
        settings.SetString("model", model->valuestring);
        if (existing_prompt != prompt->valuestring) {
            // Keep the main profile as the single source of truth. Gemini reads
            // the active profile key; duplicating the same 5 KB value in
            // "system_prompt" needlessly consumes another half of the NVS.
            settings.SetString("prompt_main", prompt->valuestring);
            settings.SetString("active_prompt", "main");
        }
        settings.SetBool("enabled", cJSON_IsTrue(enabled));
    }
    if (ecc_fields_present || clear_ecc_value) {
        Settings ecc("ecc_shin", true);
        if (clear_ecc_value) {
            ecc.SetString("backend_url", "");
            ecc.SetString("device_id", "");
            ecc.SetString("device_secret", "");
        } else {
            ecc.SetString("backend_url", ecc_url_value);
            ecc.SetString("device_id", ecc_device_value);
            ecc.SetString("device_secret", ecc_secret_value);
        }
    }

    // Verify the committed values by reopening NVS read-only. Never return or log the key.
    bool saved = false;
    {
        Settings verify("gemini", false);
        const std::string legacy_prompt = verify.GetString("system_prompt");
        const std::string active_profile = verify.GetString("active_prompt", "main");
        const PromptProfileDefinition* active_definition = FindPromptProfile(active_profile);
        const std::string verified_prompt = active_definition
            ? verify.GetString(active_definition->key,
                std::strcmp(active_definition->id, "main") == 0 ? legacy_prompt : active_definition->default_text)
            : legacy_prompt;
        saved = verify.GetString("api_key") == expected_key &&
                verify.GetString("model") == model->valuestring &&
                verified_prompt == prompt->valuestring &&
                verify.GetBool("enabled", false) == cJSON_IsTrue(enabled);
    }
    if (saved) {
        // Delete the legacy duplicate only after the selected profile and the
        // new main profile have both been verified.
        nvs_handle_t cleanup{};
        if (nvs_open("gemini", NVS_READWRITE, &cleanup) == ESP_OK) {
            size_t main_length = 0;
            const esp_err_t main_result = nvs_get_str(cleanup, "prompt_main", nullptr, &main_length);
            bool main_matches = false;
            if (main_result == ESP_OK && main_length == std::strlen(prompt->valuestring) + 1) {
                std::vector<char> main_value(main_length, '\0');
                main_matches = nvs_get_str(cleanup, "prompt_main", main_value.data(), &main_length) == ESP_OK &&
                               std::strcmp(main_value.data(), prompt->valuestring) == 0;
            }
            const std::string active_id = ReadNvsString(cleanup, "active_prompt", "main");
            const PromptProfileDefinition* active_definition = FindPromptProfile(active_id);
            bool active_profile_preserved = active_definition != nullptr;
            if (active_definition && std::strcmp(active_definition->id, "main") != 0) {
                bool active_profile_found = false;
                ReadNvsString(cleanup, active_definition->key, "", &active_profile_found);
                active_profile_preserved = active_profile_found;
            } else if (active_definition) {
                active_profile_preserved = main_matches;
            }
            if (main_matches && active_profile_preserved) {
                const esp_err_t erased = nvs_erase_key(cleanup, "system_prompt");
                if (erased == ESP_OK || erased == ESP_ERR_NVS_NOT_FOUND) nvs_commit(cleanup);
            }
            nvs_close(cleanup);
        }
    }
    bool ecc_saved = true;
    if (ecc_fields_present || clear_ecc_value) {
        Settings ecc_verify("ecc_shin", false);
        ecc_saved = ecc_verify.GetString("backend_url") == (clear_ecc_value ? "" : ecc_url_value) &&
                    ecc_verify.GetString("device_id") == (clear_ecc_value ? "" : ecc_device_value) &&
                    ecc_verify.GetString("device_secret") == (clear_ecc_value ? "" : ecc_secret_value);
    }
    bool ecc_configured_now = false;
    {
        Settings ecc_status("ecc_shin", false);
        std::string stored_secret = ecc_status.GetString("device_secret");
        ecc_configured_now = !stored_secret.empty();
        std::fill(stored_secret.begin(), stored_secret.end(), '\0');
    }
    std::fill(ecc_secret_value.begin(), ecc_secret_value.end(), '\0');
    if (cJSON_IsString(ecc_secret) && ecc_secret->valuestring) {
        std::fill(ecc_secret->valuestring, ecc_secret->valuestring + std::strlen(ecc_secret->valuestring), '\0');
    }
    const bool enabled_value = cJSON_IsTrue(enabled);
    cJSON_Delete(root);
    if (!saved || !ecc_saved) {
        SendError(req, "500 Internal Server Error", "NVS không xác nhận được cấu hình Gemini/ECC Shin đã lưu; vui lòng thử lại");
        return ESP_OK;
    }

    // A new key may have a different model entitlement; never reuse a catalog
    // fetched with the previous credential.
    if (!submitted_key.empty() || clear_api_key) {
        std::lock_guard<std::mutex> lock(gemini_model_mutex);
        gemini_model_generation.fetch_add(1);
        gemini_models.clear();
        gemini_model_error.clear();
        gemini_model_updated_ms = 0;
    }

    // A saved setting is not a live connection. Clear an old failure only when
    // there is no currently active session; an open session continues using
    // the credentials with which it was established until it is closed.
    const GeminiRuntimeStatus runtime = WebAdminServer::GetGeminiRuntimeStatus();
    if (runtime.session != "active" && runtime.session != "listening" &&
        runtime.session != "speaking") {
        const bool ready_to_connect = enabled_value && !expected_key.empty();
        WebAdminServer::SetGeminiRuntimeStatus(
            ready_to_connect ? "configured" : "disabled",
            "not_attempted", "not_started", "inactive");
    }

    cJSON* response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "message", "Đã lưu và xác minh cấu hình trong NVS. Gemini sẽ đọc cấu hình mới ở lần kết nối tiếp theo.");
    cJSON_AddBoolToObject(response, "key_configured", !expected_key.empty());
    cJSON_AddBoolToObject(response, "ecc_configured", ecc_configured_now);
    SendJson(req, response);
    return ESP_OK;
}

} // namespace

void WebAdminServer::AddGeminiDiagnosticLog(const std::string& event, const std::string& detail) {
    GeminiDiagnosticEntry entry;
    entry.time_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    entry.event = event.substr(0, 40);
    // Callers must pass curated diagnostics only, never credentials, URLs or raw payloads.
    entry.detail = detail.substr(0, kMaxGeminiLogDetail);
    std::lock_guard<std::mutex> lock(gemini_log_mutex);
    if (gemini_diagnostic_log.size() >= kMaxGeminiLogEntries) gemini_diagnostic_log.pop_front();
    gemini_diagnostic_log.push_back(entry);
}
void WebAdminServer::SetGeminiRuntimeStatus(const std::string& phase,
                                            const std::string& transport,
                                            const std::string& setup,
                                            const std::string& session,
                                            const std::string& last_error) {
    std::lock_guard<std::mutex> lock(gemini_status_mutex);
    gemini_runtime_status.phase = phase;
    gemini_runtime_status.transport = transport;
    gemini_runtime_status.setup = setup;
    gemini_runtime_status.session = session;
    gemini_runtime_status.last_error = last_error;
    gemini_runtime_status.updated_at_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
}

GeminiRuntimeStatus WebAdminServer::GetGeminiRuntimeStatus() {
    std::lock_guard<std::mutex> lock(gemini_status_mutex);
    GeminiRuntimeStatus result = gemini_runtime_status;
    const uint64_t now = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    result.age_ms = result.updated_at_ms == 0 || now < result.updated_at_ms
        ? 0 : now - result.updated_at_ms;
    return result;
}

void WebAdminServer::Start() {
    chatai::music::Initialize();
    std::lock_guard<std::mutex> lock(server_mutex);
    if (server) return;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_len = 1536;
    config.max_uri_handlers = 20;
    config.stack_size = 8192;

    if (httpd_start(&server, &config) != ESP_OK) {
        server = nullptr;
        ESP_LOGE(TAG, "Could not start local Web Admin");
        return;
    }

    const httpd_uri_t routes[] = {
        {.uri = "/api/bluetooth/status", .method = HTTP_GET, .handler = BluetoothStatusHandler, .user_ctx = nullptr},
        {.uri = "/api/bluetooth/devices", .method = HTTP_GET, .handler = BluetoothDevicesHandler, .user_ctx = nullptr},
        {.uri = "/api/bluetooth/scan/start", .method = HTTP_POST, .handler = BluetoothScanStartHandler, .user_ctx = nullptr},
        {.uri = "/api/bluetooth/scan/stop", .method = HTTP_POST, .handler = BluetoothScanStopHandler, .user_ctx = nullptr},
        {.uri = "/", .method = HTTP_GET, .handler = IndexHandler, .user_ctx = nullptr},
        {.uri = "/api/status", .method = HTTP_GET, .handler = StatusHandler, .user_ctx = nullptr},
        {.uri = "/api/audio", .method = HTTP_POST, .handler = AudioConfigPostHandler, .user_ctx = nullptr},
        {.uri = "/api/config", .method = HTTP_GET, .handler = ConfigGetHandler, .user_ctx = nullptr},
        {.uri = "/api/config", .method = HTTP_POST, .handler = ConfigPostHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/prompts", .method = HTTP_GET, .handler = PromptProfileGetHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/prompts", .method = HTTP_POST, .handler = PromptProfilePostHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/models", .method = HTTP_GET, .handler = GeminiModelsGetHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/models/refresh", .method = HTTP_POST, .handler = GeminiModelsRefreshHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/logs", .method = HTTP_GET, .handler = GeminiLogsGetHandler, .user_ctx = nullptr},
        {.uri = "/api/ecc/memory", .method = HTTP_GET, .handler = EccMemoryGetHandler, .user_ctx = nullptr},
        {.uri = "/api/ecc/memory/delete", .method = HTTP_POST, .handler = EccMemoryDeleteHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/logs/clear", .method = HTTP_POST, .handler = GeminiLogsClearHandler, .user_ctx = nullptr},
        {.uri = "/api/restart", .method = HTTP_POST, .handler = RestartHandler, .user_ctx = nullptr},
        {.uri = "/api/ota", .method = HTTP_POST, .handler = OtaUploadHandler, .user_ctx = nullptr},
        {.uri = "/api/music", .method = HTTP_POST, .handler = MusicHandler, .user_ctx = nullptr},
    };
    bool ok = true;
    for (const auto& route : routes) {
        if (httpd_register_uri_handler(server, &route) != ESP_OK) {
            ok = false;
            break;
        }
    }
    if (!ok) {
        httpd_stop(server);
        server = nullptr;
        ESP_LOGE(TAG, "Could not register local Web Admin routes");
        return;
    }
    // Advertise the existing Web Admin over mDNS. The ESP-IDF mDNS
    // component tracks the station netif, including DHCP address changes and
    // Wi-Fi reconnects, so the hostname does not depend on a fixed IP.
    esp_err_t mdns_result = mdns_init();
    if (mdns_result == ESP_OK) {
        mdns_result = mdns_hostname_set("chatai");
        if (mdns_result == ESP_OK) {
            mdns_result = mdns_instance_name_set("ChatAI TPIOS");
        }
        if (mdns_result == ESP_OK) {
            mdns_result = mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
        }
        if (mdns_result == ESP_OK) {
            ESP_LOGI(TAG, "mDNS ready: http://chatai.local");
        } else {
            ESP_LOGE(TAG, "Could not configure mDNS hostname/service: %s", esp_err_to_name(mdns_result));
        }
    } else {
        ESP_LOGE(TAG, "Could not initialize mDNS: %s; Web Admin remains available by IP", esp_err_to_name(mdns_result));
    }

    ESP_LOGI(TAG, "Local Web Admin started on port 80");
}

void WebAdminServer::Stop() {
    std::lock_guard<std::mutex> lock(server_mutex);
    if (!server) return;
    chatai::bluetooth::StopScan();
    httpd_stop(server);
    server = nullptr;
    ESP_LOGI(TAG, "Local Web Admin stopped");
}
