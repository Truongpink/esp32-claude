#include "web_admin_server.h"
#include "prompt_store.h"
#include "music_player.h"
#include "long_term_memory.h"

#include "settings.h"
#include "board.h"
#include "application.h"
#include "device_state.h"
#include "audio_codec.h"
#include "../../protocols/gemini_live_protocol.h"
#include <esp_http_server.h>
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <mdns.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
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
#include <wifi_station.h>
#include <ssid_manager.h>
#include <esp_wifi.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <cJSON.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <memory>
#include <string>
#include <vector>
#include <utility>
#include <cstring>
#include <cerrno>
#include <lwip/sockets.h>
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
std::mutex ota_mutex;
httpd_handle_t server = nullptr;
std::mutex server_mutex;
struct WebAdminRouterDiagnostics {
    size_t declared = 0;
    size_t capacity = 0;
    size_t registered = 0;
    size_t failures = 0;
    bool registration_complete = false;
    std::string last_failed_uri;
    esp_err_t last_error = ESP_OK;
};
std::mutex router_diagnostics_mutex;
WebAdminRouterDiagnostics router_diagnostics;
std::atomic<bool> restart_requested{false};
std::atomic<bool> restart_armed{false};
std::atomic<bool> wifi_reconnect_pending{false};
std::mutex gemini_status_mutex;
GeminiRuntimeStatus gemini_runtime_status;
struct GeminiDiagnosticEntry { uint64_t time_ms; std::string event; std::string detail; };
std::mutex gemini_log_mutex;
std::deque<GeminiDiagnosticEntry> gemini_diagnostic_log;
constexpr size_t kMaxGeminiLogEntries = 32;
constexpr size_t kMaxGeminiLogDetail = 180;
constexpr size_t kMaxGeminiModelResponse = 96 * 1024;
constexpr size_t kMaxGeminiChatMessages = 20;
constexpr size_t kMaxGeminiChatMessageBytes = 1024;
constexpr size_t kMaxGeminiChatPendingBytes = 4096;
struct GeminiChatEntry { uint64_t time_ms; std::string role; std::string text; };
std::mutex gemini_chat_mutex;
std::deque<GeminiChatEntry> gemini_chat_messages;
std::string gemini_chat_pending;
uint64_t gemini_chat_pending_time_ms = 0;
void PushGeminiChatEntryLocked(const std::string& role, const std::string& text) {
    if (text.empty()) return;
    if (gemini_chat_messages.size() >= kMaxGeminiChatMessages) gemini_chat_messages.pop_front();
    gemini_chat_messages.push_back({static_cast<uint64_t>(esp_timer_get_time() / 1000), role, text});
}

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


struct AssetsUploadDiagnosticState {
    bool attempted = false;
    bool in_progress = false;
    size_t request_bytes = 0;
    size_t bytes_received = 0;
    size_t bytes_written = 0;
    uint32_t recv_timeout_count = 0;
    uint32_t consecutive_timeouts = 0;
    uint32_t max_consecutive_timeouts = 0;
    int last_recv_result = 0;
    int last_recv_errno = 0;
    int last_recv_socket_error = 0;
    int last_recv_socket_fd = -1;
    std::string last_recv_error_class = "none";
    uint64_t started_ms = 0;
    uint64_t last_receive_ms = 0;
    uint64_t receive_gap_ms = 0;
    uint32_t last_erase_ms = 0;
    uint32_t max_erase_ms = 0;
    uint64_t total_erase_ms = 0;
    uint32_t last_write_ms = 0;
    uint32_t max_write_ms = 0;
    uint64_t total_write_ms = 0;
    uint32_t free_heap = 0;
    uint32_t largest_free_block = 0;
    uint32_t http_stack_high_water_bytes = 0;
    std::string stage = "idle";
    std::string result = "none";
    std::string handler_return = "not_started";
};
std::mutex assets_upload_diag_mutex;
AssetsUploadDiagnosticState assets_upload_diag;
std::atomic<int> assets_last_wifi_disconnect_reason{-1};
std::atomic<bool> assets_wifi_event_handler_registered{false};

void AssetsWifiEventHandler(void*, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED && event_data) {
        const auto* event = static_cast<const wifi_event_sta_disconnected_t*>(event_data);
        assets_last_wifi_disconnect_reason.store(static_cast<int>(event->reason));
    }
}

void BeginAssetsUploadDiagnostic(size_t request_bytes) {
    std::lock_guard<std::mutex> lock(assets_upload_diag_mutex);
    assets_upload_diag = AssetsUploadDiagnosticState{};
    assets_upload_diag.attempted = true;
    assets_upload_diag.in_progress = true;
    assets_upload_diag.request_bytes = request_bytes;
    assets_upload_diag.started_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    assets_upload_diag.stage = "preflight";
    assets_upload_diag.result = "running";
    assets_upload_diag.free_heap = static_cast<uint32_t>(esp_get_free_heap_size());
    assets_upload_diag.largest_free_block =
        static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    assets_upload_diag.http_stack_high_water_bytes =
        static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t));
}

void SetAssetsUploadDiagnosticStage(const char* stage) {
    std::lock_guard<std::mutex> lock(assets_upload_diag_mutex);
    assets_upload_diag.stage = stage ? stage : "unknown";
}

void RecordAssetsUploadReceive(size_t received, size_t written, int recv_result, bool timeout,
                               int recv_errno = 0, int socket_error = 0, int socket_fd = -1) {
    const uint64_t now_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    std::lock_guard<std::mutex> lock(assets_upload_diag_mutex);
    assets_upload_diag.bytes_received = received;
    assets_upload_diag.bytes_written = written;
    assets_upload_diag.last_recv_result = recv_result;
    assets_upload_diag.last_recv_errno = recv_errno;
    assets_upload_diag.last_recv_socket_error = socket_error;
    assets_upload_diag.last_recv_socket_fd = socket_fd;
    assets_upload_diag.last_recv_error_class = timeout ? "timeout" :
        (recv_result == 0 ? "peer_closed" : (recv_result < 0 ? "socket_error" : "data"));
    if (timeout) {
        ++assets_upload_diag.recv_timeout_count;
        ++assets_upload_diag.consecutive_timeouts;
        assets_upload_diag.max_consecutive_timeouts =
            std::max(assets_upload_diag.max_consecutive_timeouts, assets_upload_diag.consecutive_timeouts);
    } else if (recv_result > 0) {
        if (assets_upload_diag.last_receive_ms != 0 && now_ms >= assets_upload_diag.last_receive_ms) {
            assets_upload_diag.receive_gap_ms = now_ms - assets_upload_diag.last_receive_ms;
        }
        assets_upload_diag.last_receive_ms = now_ms;
        assets_upload_diag.consecutive_timeouts = 0;
    }
}

void RecordAssetsUploadFlash(bool erase, uint32_t elapsed_ms, size_t received, size_t written) {
    std::lock_guard<std::mutex> lock(assets_upload_diag_mutex);
    assets_upload_diag.bytes_received = received;
    assets_upload_diag.bytes_written = written;
    if (erase) {
        assets_upload_diag.last_erase_ms = elapsed_ms;
        assets_upload_diag.max_erase_ms = std::max(assets_upload_diag.max_erase_ms, elapsed_ms);
        assets_upload_diag.total_erase_ms += elapsed_ms;
    } else {
        assets_upload_diag.last_write_ms = elapsed_ms;
        assets_upload_diag.max_write_ms = std::max(assets_upload_diag.max_write_ms, elapsed_ms);
        assets_upload_diag.total_write_ms += elapsed_ms;
    }
}

void FinishAssetsUploadDiagnostic(const char* result, const char* stage, const char* handler_return,
                                  size_t received, size_t written) {
    std::lock_guard<std::mutex> lock(assets_upload_diag_mutex);
    assets_upload_diag.in_progress = false;
    assets_upload_diag.result = result ? result : "unknown";
    assets_upload_diag.stage = stage ? stage : "unknown";
    assets_upload_diag.handler_return = handler_return ? handler_return : "unknown";
    assets_upload_diag.bytes_received = received;
    assets_upload_diag.bytes_written = written;
    assets_upload_diag.free_heap = static_cast<uint32_t>(esp_get_free_heap_size());
    assets_upload_diag.largest_free_block =
        static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    assets_upload_diag.http_stack_high_water_bytes =
        static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t));
}

constexpr size_t kAssetsSlotSize = 4 * 1024 * 1024;
uint8_t ReadAssetsActiveSlot() {
    nvs_handle_t handle{}; uint8_t slot = 0;
    if (nvs_open("assets_ab", NVS_READONLY, &handle) == ESP_OK) {
        (void)nvs_get_u8(handle, "active", &slot); nvs_close(handle);
    }
    return slot < 2 ? slot : 0;
}
bool WriteAssetsActiveSlot(uint8_t slot) {
    if (slot > 1) return false;
    nvs_handle_t handle{};
    if (nvs_open("assets_ab", NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t result = nvs_set_u8(handle, "active", slot);
    if (result == ESP_OK) result = nvs_commit(handle);
    uint8_t verified = 0xFF;
    if (result == ESP_OK) result = nvs_get_u8(handle, "active", &verified);
    nvs_close(handle);
    return result == ESP_OK && verified == slot;
}
bool ValidateAssetsSlot(const esp_partition_t* partition, uint8_t slot,
                        bool require_wake_model, size_t expected_image_size = 0) {
    if (!partition || slot > 1 || partition->size < 2 * kAssetsSlotSize) return false;
    const size_t base = static_cast<size_t>(slot) * kAssetsSlotSize;
    uint32_t header[3]{};
    if (esp_partition_read(partition, base, header, sizeof(header)) != ESP_OK) return false;
    const uint32_t count = header[0], expected = header[1] & 0xFFFF, payload = header[2];
    if (!count || count > 256 || !payload || payload > kAssetsSlotSize - 12 ||
        static_cast<uint64_t>(count) * 44 > payload ||
        (expected_image_size && expected_image_size != 12 + payload)) return false;
    std::vector<uint8_t> chunk(4096); uint32_t checksum = 0; size_t done = 0;
    while (done < payload) {
        const size_t n = std::min(chunk.size(), static_cast<size_t>(payload) - done);
        if (esp_partition_read(partition, base + 12 + done, chunk.data(), n) != ESP_OK) return false;
        for (size_t i = 0; i < n; ++i) checksum = (checksum + chunk[i]) & 0xFFFF;
        done += n;
    }
    if (checksum != expected) return false;
    const size_t table_size = static_cast<size_t>(count) * 44;
    std::vector<uint8_t> table(table_size);
    if (esp_partition_read(partition, base + 12, table.data(), table.size()) != ESP_OK) return false;
    auto locate = [&](const std::string& wanted, uint32_t& size, size_t& offset) {
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* e = table.data() + static_cast<size_t>(i) * 44;
            char name[33]{}; std::memcpy(name, e, 32);
            uint32_t file_size = 0, relative = 0;
            std::memcpy(&file_size, e + 32, 4); std::memcpy(&relative, e + 36, 4);
            if (wanted != name) continue;
            if (relative > payload - table_size ||
                file_size + 2 > payload - table_size - relative) return false;
            offset = base + 12 + table_size + relative;
            uint8_t magic[2]{};
            if (esp_partition_read(partition, offset, magic, sizeof(magic)) != ESP_OK ||
                magic[0] != 'Z' || magic[1] != 'Z') return false;
            offset += 2;  // Assets::LvglStrategy::GetAssetData strips this prefix.
            size = file_size; return true;
        }
        return false;
    };
    uint32_t index_size = 0; size_t index_offset = 0;
    if (!locate("index.json", index_size, index_offset) || !index_size || index_size > 16384) return false;
    std::vector<char> index_data(index_size);
    if (esp_partition_read(partition, index_offset, index_data.data(), index_data.size()) != ESP_OK) return false;
    cJSON* index = cJSON_ParseWithLength(index_data.data(), index_data.size());
    if (!index) return false;
    if (!require_wake_model) { cJSON_Delete(index); return true; }
    const cJSON* srmodels = cJSON_GetObjectItemCaseSensitive(index, "srmodels");
    const cJSON* mn = cJSON_GetObjectItemCaseSensitive(index, "multinet_model");
    const cJSON* language = mn ? cJSON_GetObjectItemCaseSensitive(mn, "language") : nullptr;
    const cJSON* commands = mn ? cJSON_GetObjectItemCaseSensitive(mn, "commands") : nullptr;
    bool phrases_ok = cJSON_IsString(language) && std::strcmp(language->valuestring, "en") == 0 &&
                      cJSON_IsArray(commands);
    bool has_wake_command = false;
    for (int i = 0; cJSON_IsArray(commands) && i < cJSON_GetArraySize(commands); ++i) {
        const cJSON* item = cJSON_GetArrayItem(commands, i);
        const cJSON* command = item ? cJSON_GetObjectItemCaseSensitive(item, "command") : nullptr;
        const cJSON* action = item ? cJSON_GetObjectItemCaseSensitive(item, "action") : nullptr;
        if (cJSON_IsString(command) && command->valuestring &&
            std::strlen(command->valuestring) >= 2 && std::strlen(command->valuestring) <= 48 &&
            cJSON_IsString(action) && std::strcmp(action->valuestring, "wake") == 0) {
            has_wake_command = true;
            break;
        }
    }
    phrases_ok = phrases_ok && has_wake_command;
    uint32_t model_size = 0; size_t model_offset = 0;
    const bool has_model_file = cJSON_IsString(srmodels) &&
        locate(srmodels->valuestring, model_size, model_offset) && model_size >= 40;
    cJSON_Delete(index);
    if (!phrases_ok || !has_model_file) return false;

    // ESP-SR model_path.c packs a little-endian model count followed by
    // 32-byte model names, 32-bit file counts, then 40-byte file descriptors.
    // Parse that table (not arbitrary binary payload bytes) and require mn6_en.
    const size_t metadata_size = std::min(static_cast<size_t>(8192), static_cast<size_t>(model_size));
    std::vector<uint8_t> metadata(metadata_size);
    if (esp_partition_read(partition, model_offset, metadata.data(), metadata.size()) != ESP_OK ||
        metadata_size < 4) return false;
    auto read_u32 = [&metadata](size_t offset) -> uint32_t {
        return static_cast<uint32_t>(metadata[offset]) |
               (static_cast<uint32_t>(metadata[offset + 1]) << 8) |
               (static_cast<uint32_t>(metadata[offset + 2]) << 16) |
               (static_cast<uint32_t>(metadata[offset + 3]) << 24);
    };
    const uint32_t model_count = read_u32(0);
    if (model_count == 0 || model_count > 32) return false;
    size_t cursor = 4;
    bool mn6_found = false;
    for (uint32_t i = 0; i < model_count; ++i) {
        if (cursor + 36 > metadata_size) return false;
        char model_name[33]{};
        std::memcpy(model_name, metadata.data() + cursor, 32);
        cursor += 32;
        const uint32_t file_count = read_u32(cursor);
        cursor += 4;
        if (file_count == 0 || file_count > 128 ||
            static_cast<uint64_t>(cursor) + static_cast<uint64_t>(file_count) * 40 > metadata_size) return false;
        if (std::strcmp(model_name, "mn6_en") == 0) mn6_found = true;
        cursor += static_cast<size_t>(file_count) * 40;
    }
    return mn6_found;
}
uint8_t ReadWakeWordSetting(const char* key) {
    nvs_handle_t handle{}; uint8_t value = 1;
    if (nvs_open("wake_word", NVS_READONLY, &handle) == ESP_OK) {
        (void)nvs_get_u8(handle, key, &value); nvs_close(handle);
    }
    return value ? 1 : 0;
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


// OTA diagnostics are strictly read-only: inspect partition metadata and app descriptors only.
void AddOtaPartitionDiagnostic(cJSON* parent, const char* key, const esp_partition_t* partition) {
    if (parent == nullptr || key == nullptr) return;
    cJSON* item = cJSON_CreateObject();
    if (item == nullptr) return;
    cJSON_AddBoolToObject(item, "found", partition != nullptr);
    if (partition != nullptr) {
        cJSON_AddStringToObject(item, "label", partition->label);
        cJSON_AddNumberToObject(item, "address", static_cast<double>(partition->address));
        cJSON_AddNumberToObject(item, "size", static_cast<double>(partition->size));
        if (partition->type == ESP_PARTITION_TYPE_APP) {
            cJSON_AddStringToObject(item, "ota_state", OtaStateName(partition));
            esp_app_desc_t description{};
            const bool descriptor_readable =
                esp_ota_get_partition_description(partition, &description) == ESP_OK;
            cJSON_AddBoolToObject(item, "descriptor_readable", descriptor_readable);
            if (descriptor_readable) {
                cJSON_AddStringToObject(item, "version", description.version);
                cJSON_AddStringToObject(item, "project_name", description.project_name);
            }
        }
    }
    cJSON_AddItemToObject(parent, key, item);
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

    WebAdminRouterDiagnostics router;
    {
        std::lock_guard<std::mutex> router_lock(router_diagnostics_mutex);
        router = router_diagnostics;
    }
    const size_t router_free_slots = router.capacity > router.registered
        ? router.capacity - router.registered : 0;
    const char* router_risk = router.failures > 0 ||
        (router.registration_complete && router.registered != router.declared) ? "critical" :
        (!router.registration_complete ? "starting" :
         (router.capacity < router.declared || router_free_slots == 0 ? "warning" : "safe"));
    cJSON_AddNumberToObject(root, "router_declared", static_cast<double>(router.declared));
    cJSON_AddNumberToObject(root, "router_registered", static_cast<double>(router.registered));
    cJSON_AddNumberToObject(root, "router_capacity", static_cast<double>(router.capacity));
    cJSON_AddNumberToObject(root, "router_free_slots", static_cast<double>(router_free_slots));
    cJSON_AddNumberToObject(root, "router_failures", static_cast<double>(router.failures));
    cJSON_AddBoolToObject(root, "router_ready",
                          router.registration_complete && router.failures == 0 &&
                          router.registered == router.declared);
    cJSON_AddStringToObject(root, "router_risk", router_risk);
    cJSON_AddStringToObject(root, "router_last_failed_uri", router.last_failed_uri.c_str());
    cJSON_AddStringToObject(root, "router_last_error", esp_err_to_name(router.last_error));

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

    const char* device_state_name = "unknown";
    switch (Application::GetInstance().GetDeviceState()) {
        case kDeviceStateStarting: device_state_name = "starting"; break;
        case kDeviceStateWifiConfiguring: device_state_name = "wifi_configuring"; break;
        case kDeviceStateIdle: device_state_name = "idle"; break;
        case kDeviceStateConnecting: device_state_name = "connecting"; break;
        case kDeviceStateListening: device_state_name = "listening"; break;
        case kDeviceStateSpeaking: device_state_name = "speaking"; break;
        case kDeviceStateNotifying: device_state_name = "notifying"; break;
        case kDeviceStateUpgrading: device_state_name = "upgrading"; break;
        case kDeviceStateActivating: device_state_name = "activating"; break;
        case kDeviceStateAudioTesting: device_state_name = "audio_testing"; break;
        case kDeviceStateFatalError: device_state_name = "fatal_error"; break;
        default: break;
    }
    cJSON_AddStringToObject(root, "device_state", device_state_name);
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
    const esp_partition_t* ota0 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, "ota_0");
    const esp_partition_t* ota1 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, "ota_1");
    const esp_partition_t* otadata = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, "otadata");
    const esp_partition_t* next_update = esp_ota_get_next_update_partition(nullptr);
    cJSON_AddStringToObject(root, "next_update_partition",
                            next_update ? next_update->label : "unknown");
    cJSON* ota_partitions = cJSON_CreateObject();
    if (ota_partitions != nullptr) {
        AddOtaPartitionDiagnostic(ota_partitions, "ota_0", ota0);
        AddOtaPartitionDiagnostic(ota_partitions, "ota_1", ota1);
        AddOtaPartitionDiagnostic(ota_partitions, "otadata", otadata);
        cJSON_AddItemToObject(root, "ota_partitions", ota_partitions);
    }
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

    // Read-only wake/model diagnostics. Read only the assets partition descriptor
    // and its first 12 bytes; never erase, write, mount, or alter any partition.
    const esp_partition_t* assets_partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "assets");
    cJSON_AddBoolToObject(root, "assets_partition_found", assets_partition != nullptr);
    if (assets_partition != nullptr) {
        cJSON_AddStringToObject(root, "assets_partition_label", assets_partition->label);
        cJSON_AddNumberToObject(root, "assets_partition_address", assets_partition->address);
        cJSON_AddNumberToObject(root, "assets_partition_size", assets_partition->size);
        uint32_t assets_header[3]{};
        const bool assets_header_readable =
            esp_partition_read(assets_partition, 0, assets_header, sizeof(assets_header)) == ESP_OK;
        cJSON_AddBoolToObject(root, "assets_header_readable", assets_header_readable);
        if (assets_header_readable) {
            cJSON_AddNumberToObject(root, "assets_header_word0", assets_header[0]);
            cJSON_AddNumberToObject(root, "assets_header_word1", assets_header[1]);
            cJSON_AddNumberToObject(root, "assets_header_word2", assets_header[2]);
        }
        const uint8_t active_slot = ReadAssetsActiveSlot();
        uint32_t active_header[3]{};
        const bool active_header_readable = assets_partition->size >= 2 * kAssetsSlotSize &&
            esp_partition_read(assets_partition, static_cast<size_t>(active_slot) * kAssetsSlotSize,
                               active_header, sizeof(active_header)) == ESP_OK;
        const bool active_header_plausible = active_header_readable && active_header[0] > 0 &&
            active_header[2] > 0 && active_header[2] <= kAssetsSlotSize - sizeof(active_header);
        cJSON_AddStringToObject(root, "assets_ab_active_slot", active_slot == 0 ? "A" : "B");
        cJSON_AddNumberToObject(root, "assets_ab_slot_size", static_cast<double>(kAssetsSlotSize));
        cJSON_AddBoolToObject(root, "assets_ab_layout_ready", assets_partition->size >= 2 * kAssetsSlotSize);
        cJSON_AddBoolToObject(root, "assets_ab_active_header_plausible", active_header_plausible);
    }

    auto& audio_service = Application::GetInstance().GetAudioService();
    cJSON_AddBoolToObject(root, "wake_engine_available", audio_service.IsAfeWakeWord());
    const std::vector<std::string> wake_words = audio_service.GetWakeWords();
    cJSON_AddBoolToObject(root, "wake_detector_running",
                          audio_service.IsWakeWordRunning() && !wake_words.empty());
    cJSON* wake_words_json = cJSON_CreateArray();
    if (wake_words_json != nullptr) {
        for (const auto& word : wake_words) {
            cJSON_AddItemToArray(wake_words_json, cJSON_CreateString(word.c_str()));
        }
        cJSON_AddItemToObject(root, "wake_words", wake_words_json);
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

    LongTermMemoryStatus memory_status;
    LongTermMemory::GetStatus(memory_status);
    cJSON_AddBoolToObject(root, "memory_partition_found", memory_status.partition_found);
    cJSON_AddStringToObject(root, "memory_partition_label", "memory");
    cJSON_AddNumberToObject(root, "memory_partition_address", memory_status.address);
    cJSON_AddNumberToObject(root, "memory_partition_size", memory_status.size);
    cJSON_AddBoolToObject(root, "memory_filesystem_mounted", memory_status.filesystem_mounted);
    cJSON_AddNumberToObject(root, "memory_total_bytes",
                            static_cast<double>(memory_status.total_bytes));
    cJSON_AddNumberToObject(root, "memory_used_bytes",
                            static_cast<double>(memory_status.used_bytes));
    const size_t memory_free_bytes = memory_status.stats_available &&
        memory_status.total_bytes >= memory_status.used_bytes
        ? memory_status.total_bytes - memory_status.used_bytes : 0;
    cJSON_AddNumberToObject(root, "memory_free_bytes",
                            static_cast<double>(memory_free_bytes));
    const char* memory_state = !memory_status.partition_found ? "not_found" :
        (memory_status.address != 0x720000 || memory_status.size != 0x0E0000)
            ? "geometry_mismatch" :
        !memory_status.filesystem_mounted ? "not_mounted" :
        !memory_status.stats_available ? "filesystem_error" : "mounted";
    cJSON_AddStringToObject(root, "memory_status", memory_state);
    cJSON_AddStringToObject(root, "memory_last_error",
                            esp_err_to_name(memory_status.last_error));
    LongTermMemoryDiagnosticsStatus memory_diagnostics;
    LongTermMemory::GetDiagnosticsStatus(memory_diagnostics);
    cJSON_AddBoolToObject(root, "memory_diagnostics_completed", memory_diagnostics.completed);
    cJSON_AddNumberToObject(root, "memory_diagnostics_ram_passed", static_cast<double>(memory_diagnostics.ram_passed));
    cJSON_AddNumberToObject(root, "memory_diagnostics_ram_total", static_cast<double>(memory_diagnostics.ram_total));
    cJSON_AddNumberToObject(root, "memory_diagnostics_littlefs_passed", static_cast<double>(memory_diagnostics.littlefs_passed));
    cJSON_AddNumberToObject(root, "memory_diagnostics_littlefs_total", static_cast<double>(memory_diagnostics.littlefs_total));
    cJSON_AddStringToObject(root, "memory_diagnostics_reboot_status", memory_diagnostics.reboot_status.c_str());
    cJSON_AddStringToObject(root, "memory_diagnostics_overall", memory_diagnostics.overall_status.c_str());
    cJSON_AddStringToObject(root, "memory_diagnostics_failures", memory_diagnostics.failures.c_str());
    cJSON_AddNumberToObject(root, "memory_diagnostics_uptime_ms", static_cast<double>(memory_diagnostics.uptime_ms));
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
bool IsSameOriginBrowserRequest(httpd_req_t* req);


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

bool IsGeminiTransportBusy() {
    const GeminiRuntimeStatus status = WebAdminServer::GetGeminiRuntimeStatus();
    return status.transport == "connecting" || status.transport == "connected";
}

// A connected Gemini session can remain ready while the device is in Standby.
// Only block configuration writes during connection setup or active audio turns.
bool IsGeminiAudioBusy() {
    const GeminiRuntimeStatus status = WebAdminServer::GetGeminiRuntimeStatus();
    return status.transport == "connecting" ||
           status.setup == "waiting" ||
           status.session == "listening" ||
           status.session == "speaking";
}

bool IsXiaozhiAudioBusy() {
    switch (Application::GetInstance().GetDeviceState()) {
        case kDeviceStateConnecting:
        case kDeviceStateListening:
        case kDeviceStateSpeaking:
        case kDeviceStateNotifying:
        case kDeviceStateUpgrading:
        case kDeviceStateAudioTesting:
            return true;
        default:
            return false;
    }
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
    const std::string content = ReadPromptProfile(handle, profile,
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
        SendError(req, "413 Content Too Large", "Prompt tối đa 10.000 byte UTF-8."); return ESP_OK;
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
        SendError(req, "413 Content Too Large", "Prompt mặc định vượt giới hạn 10.000 byte.");
        return ESP_OK;
    }
    if (content.find('\0') != std::string::npos) {
        SendError(req, "400 Bad Request", "Prompt chứa ký tự NUL không hợp lệ."); return ESP_OK;
    }
    std::unique_lock<std::mutex> prompt_operation_lock(ota_mutex, std::try_to_lock);
    if (!prompt_operation_lock.owns_lock() || IsGeminiTransportBusy() || IsXiaozhiAudioBusy()) {
        SendError(req, "409 Conflict", "Không ghi Prompt khi XiaoZhi/Gemini đang hội thoại, OTA hoặc Bluetooth scan đang chạy. Hãy chờ thiết bị về trạng thái rảnh rồi thử lại.");
        return ESP_OK;
    }

    nvs_handle_t handle{};
    esp_err_t result = nvs_open("gemini", NVS_READWRITE, &handle);
    if (result != ESP_OK) { SendError(req, "503 Service Unavailable", esp_err_to_name(result)); return ESP_OK; }

    const std::string legacy_prompt = ReadNvsString(handle, "system_prompt",
        "Bạn là trợ lý ChatAI TPIOS. Hãy giao tiếp tự nhiên, thân thiện và rõ ràng bằng tiếng Việt. Chỉ trả lời bằng giọng nói trong phiên hội thoại thời gian thực.");
    const std::string profile_fallback = std::strcmp(profile->id, "main") == 0
        ? legacy_prompt : std::string(profile->default_text);
    bool previous_exists = false;
    const std::string previous_content =
        ReadPromptProfile(handle, profile, profile_fallback, &previous_exists);

    // Preserve a legacy main prompt in Flash before switching away from main.
    // The legacy NVS copy is retained as a fallback until the new copy verifies.
    if (activate && std::strcmp(profile->id, "main") != 0) {
        std::string main_flash;
        bool main_flash_found = false;
        result = PromptStore::Read("main", main_flash, main_flash_found);
        if (result == ESP_OK && !main_flash_found) {
            const PromptProfileDefinition* main_profile = FindPromptProfile("main");
            bool main_legacy_found = false;
            const std::string main_legacy =
                ReadPromptProfile(handle, main_profile, "", &main_legacy_found);
            if (main_legacy_found) {
                result = PromptStore::Save("main", main_legacy, main_legacy, true);
                if (result != ESP_OK) {
                    nvs_close(handle);
                    SendError(req, "500 Internal Server Error",
                              "Không thể sao lưu Prompt chính cũ vào Flash; dữ liệu NVS cũ vẫn được giữ.");
                    return ESP_OK;
                }
            }
        } else if (result != ESP_OK) {
            nvs_close(handle);
            SendError(req, "503 Service Unavailable", "Không thể kiểm tra vùng lưu Prompt Flash.");
            return ESP_OK;
        }
    }

    result = PromptStore::Save(profile->id, content, previous_content, previous_exists);
    if (result != ESP_OK) {
        nvs_close(handle);
        if (result == ESP_ERR_INVALID_SIZE) {
            SendError(req, "413 Content Too Large", "Prompt vượt giới hạn 10.000 byte UTF-8.");
        } else if (result == ESP_ERR_NO_MEM) {
            SendError(req, "503 Service Unavailable", "Không đủ RAM nội bộ để ghi Prompt an toàn.");
        } else {
            SendError(req, "500 Internal Server Error",
                      "Không lưu được Prompt vào Flash. Bản Prompt cũ được giữ nếu giao dịch chưa hoàn tất.");
        }
        return ESP_OK;
    }

    if (activate) {
        result = nvs_set_str(handle, "active_prompt", profile->id);
        if (result == ESP_OK) result = nvs_commit(handle);
        if (result != ESP_OK) {
            nvs_close(handle);
            SendError(req, "500 Internal Server Error",
                      "Prompt đã lưu vào Flash nhưng không cập nhật được hồ sơ đang dùng trong NVS.");
            return ESP_OK;
        }
    }
    nvs_close(handle);

    std::string verified;
    bool verified_found = false;
    result = PromptStore::Read(profile->id, verified, verified_found);
    if (result != ESP_OK || !verified_found || verified != content) {
        SendError(req, "500 Internal Server Error", "Flash không xác minh được Prompt sau khi lưu.");
        return ESP_OK;
    }
    if (activate) {
        nvs_handle_t verify{};
        result = nvs_open("gemini", NVS_READONLY, &verify);
        const bool active_ok = result == ESP_OK &&
            ReadNvsString(verify, "active_prompt", "") == profile->id;
        if (result == ESP_OK) nvs_close(verify);
        if (!active_ok) {
            SendError(req, "500 Internal Server Error", "Không xác minh được hồ sơ Prompt đang hoạt động.");
            return ESP_OK;
        }
    }

    cJSON* response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "active", activate);
    cJSON_AddBoolToObject(response, "reset_default", reset_default);
    cJSON_AddStringToObject(response, "message", reset_default
        ? "Đã khôi phục Prompt mặc định và xác minh lưu thành công vào Flash."
        : activate
            ? "Đã lưu và chọn Prompt trong Flash. Gemini áp dụng từ phiên kết nối tiếp theo."
            : "Đã lưu Prompt và xác minh thành công trong Flash.");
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
    const std::string active_fallback = active_definition
        ? (std::strcmp(active_definition->id, "main") == 0 ? legacy_prompt : active_definition->default_text)
        : legacy_prompt;
    const std::string active_prompt = active_definition
        ? ReadPromptFromSettings(settings, active_definition, active_fallback)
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


esp_err_t TavilyConfigGetHandler(httpd_req_t* req) {
    if (!IsSameOrigin(req)) {
        SendError(req, "403 Forbidden", "Cross-origin request rejected");
        return ESP_OK;
    }
    Settings settings("tavily", false);
    std::string stored_key = settings.GetString("api_key");
    const bool configured = !stored_key.empty();
    std::fill(stored_key.begin(), stored_key.end(), '\0');
    cJSON* root = cJSON_CreateObject();
    if (!root) {
        SendError(req, "500 Internal Server Error", "Không đủ bộ nhớ để đọc cấu hình Tavily.");
        return ESP_OK;
    }
    cJSON_AddBoolToObject(root, "key_configured", configured);
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t TavilyConfigPostHandler(httpd_req_t* req) {
    if (!IsSameOriginBrowserRequest(req)) {
        SendError(req, "403 Forbidden", "Same-origin browser request required");
        return ESP_OK;
    }
    if (req->content_len == 0 || req->content_len > 512) {
        SendError(req, "400 Bad Request", "Dữ liệu Tavily không hợp lệ hoặc vượt giới hạn.");
        return ESP_OK;
    }
    std::string body(req->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) {
            std::fill(body.begin(), body.end(), '\0');
            SendError(req, "400 Bad Request", "Không nhận đủ dữ liệu cấu hình Tavily.");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    if (!cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        std::fill(body.begin(), body.end(), '\0');
        SendError(req, "400 Bad Request", "JSON cấu hình Tavily không hợp lệ.");
        return ESP_OK;
    }
    const cJSON* key = cJSON_GetObjectItemCaseSensitive(root, "api_key");
    const cJSON* clear_key = cJSON_GetObjectItemCaseSensitive(root, "clear_api_key");
    const bool key_valid = !key || cJSON_IsString(key);
    const bool clear_valid = !clear_key || cJSON_IsBool(clear_key);
    const bool clear = cJSON_IsTrue(clear_key);
    std::string submitted = cJSON_IsString(key) && key->valuestring ? key->valuestring : "";
    if (cJSON_IsString(key) && key->valuestring)
        std::fill(key->valuestring, key->valuestring + std::strlen(key->valuestring), '\0');
    std::fill(body.begin(), body.end(), '\0');
    cJSON_Delete(root);
    struct WipeSubmitted { std::string& value; ~WipeSubmitted() { std::fill(value.begin(), value.end(), '\0'); } } wipe{submitted};

    if (!key_valid || !clear_valid ||
        (!clear && submitted.empty()) || (clear && !submitted.empty())) {
        SendError(req, "400 Bad Request", "Hãy nhập API Key mới hoặc chọn xóa key đã lưu.");
        return ESP_OK;
    }
    if (submitted.size() > 256 ||
        std::any_of(submitted.begin(), submitted.end(),
                    [](unsigned char ch) { return std::isspace(ch) != 0; })) {
        SendError(req, "400 Bad Request", "Tavily API Key tối đa 256 ký tự và không chứa khoảng trắng.");
        return ESP_OK;
    }
    std::unique_lock<std::mutex> operation_lock(ota_mutex, std::try_to_lock);
    if (!operation_lock.owns_lock()) {
        SendError(req, "409 Conflict", "Không thay đổi Tavily API Key trong khi OTA đang chạy.");
        return ESP_OK;
    }
    {
        Settings settings("tavily", true);
        settings.SetString("api_key", clear ? "" : submitted);
    }
    Settings verify("tavily", false);
    std::string verified_key = verify.GetString("api_key");
    const bool saved = verified_key == (clear ? "" : submitted);
    std::fill(verified_key.begin(), verified_key.end(), '\0');
    if (!saved) {
        SendError(req, "500 Internal Server Error", "Không xác minh được Tavily API Key sau khi lưu NVS.");
        return ESP_OK;
    }
    cJSON* response = cJSON_CreateObject();
    if (!response) {
        SendError(req, "500 Internal Server Error", "Không đủ bộ nhớ để xác nhận cấu hình Tavily.");
        return ESP_OK;
    }
    cJSON_AddBoolToObject(response, "key_configured", !clear);
    cJSON_AddStringToObject(response, "message", clear
        ? "Đã xóa Tavily API Key khỏi NVS."
        : "Đã lưu và xác minh Tavily API Key trong NVS. Key không được trả lại cho trình duyệt.");
    SendJson(req, response);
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

bool IsSameOriginBrowserRequest(httpd_req_t* req) {
    const size_t origin_length = httpd_req_get_hdr_value_len(req, "Origin");
    const size_t host_length = httpd_req_get_hdr_value_len(req, "Host");
    if (origin_length == 0 || origin_length >= 128 || host_length == 0 || host_length >= 128) {
        return false;
    }

    char origin[128]{};
    char host[128]{};
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) {
        return false;
    }

    constexpr char kHttpPrefix[] = "http://";
    const std::string origin_value(origin);
    if (origin_value.compare(0, sizeof(kHttpPrefix) - 1, kHttpPrefix) != 0) return false;

    std::string authority = origin_value.substr(sizeof(kHttpPrefix) - 1);
    std::string host_value(host);
    if (authority.empty() || authority.find_first_of("/?#@") != std::string::npos) return false;

    auto normalize_authority = [](std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (value.size() > 1 && value.back() == '.') value.pop_back();
        if (value.size() > 3 && value.compare(value.size() - 3, 3, ":80") == 0) {
            value.resize(value.size() - 3);
        }
        return value;
    };

    const std::string normalized_origin = normalize_authority(authority);
    const std::string normalized_host = normalize_authority(host_value);
    if (normalized_origin != normalized_host) return false;

    const std::string device_ip = normalize_authority(WifiManager::GetInstance().GetIpAddress());
    return (!device_ip.empty() && normalized_host == device_ip) ||
           normalized_host == "chatai.local" ||
           normalized_host == "chatai-tpios.local";
}


esp_err_t GeminiWakeHandler(httpd_req_t* req) {
    if (!IsSameOriginBrowserRequest(req)) {
        SendError(req, "403 Forbidden", "Yêu cầu đánh thức không cùng nguồn với Web Admin.");
        return ESP_OK;
    }
    if (req->content_len != 0) {
        SendError(req, "400 Bad Request", "Yêu cầu đánh thức không cần phần thân dữ liệu.");
        return ESP_OK;
    }
    if (IsOtaBusy()) {
        SendError(req, "409 Conflict", "Không thể đánh thức Gemini trong khi OTA đang chạy.");
        return ESP_OK;
    }
    auto& application = Application::GetInstance();
    if (application.GetDeviceState() != kDeviceStateIdle) {
        SendError(req, "409 Conflict", "ESP32 không ở Standby. Không gửi lệnh đánh thức trùng khi thiết bị đang bận.");
        return ESP_OK;
    }
    Settings settings("gemini", false);
    if (!settings.GetBool("enabled", false)) {
        SendError(req, "409 Conflict", "Gemini Live đang tắt. Hãy bật Gemini trong Web Admin trước.");
        return ESP_OK;
    }
    if (settings.GetString("api_key").empty()) {
        SendError(req, "409 Conflict", "Chưa cấu hình Gemini API key trên ESP32.");
        return ESP_OK;
    }

    // Reuse the same event-driven transition as the physical BOOT button.
    // Repeated HTTP requests coalesce into the existing event-group bit.
    application.ToggleChatState();

    cJSON* response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "accepted", true);
    cJSON_AddStringToObject(response, "device_state", "connecting");
    cJSON_AddStringToObject(response, "message", "ESP32 đã nhận lệnh. Đang mở phiên Gemini Live...");
    SendJson(req, response, "202 Accepted");
    return ESP_OK;
}

esp_err_t GeminiChatHandler(httpd_req_t* req) {
    if (req->method == HTTP_GET) {
        if (!IsSameOrigin(req)) {
            SendError(req, "403 Forbidden", "Yêu cầu đọc hội thoại không cùng nguồn Web Admin.");
            return ESP_OK;
        }
        std::deque<GeminiChatEntry> messages;
        std::string pending;
        uint64_t pending_time_ms = 0;
        {
            std::lock_guard<std::mutex> lock(gemini_chat_mutex);
            messages = gemini_chat_messages;
            pending = gemini_chat_pending;
            pending_time_ms = gemini_chat_pending_time_ms;
        }
        cJSON* root = cJSON_CreateObject();
        cJSON* entries = root ? cJSON_AddArrayToObject(root, "messages") : nullptr;
        if (!root || !entries) {
            cJSON_Delete(root);
            SendError(req, "500 Internal Server Error", "Không đủ bộ nhớ để đọc hội thoại Gemini.");
            return ESP_OK;
        }
        for (const auto& message : messages) {
            cJSON* item = cJSON_CreateObject();
            if (!item ||
                !cJSON_AddStringToObject(item, "role", message.role.c_str()) ||
                !cJSON_AddStringToObject(item, "text", message.text.c_str()) ||
                !cJSON_AddNumberToObject(item, "time_ms", static_cast<double>(message.time_ms)) ||
                !cJSON_AddItemToArray(entries, item)) {
                cJSON_Delete(item);
                cJSON_Delete(root);
                SendError(req, "500 Internal Server Error", "Không thể tạo danh sách hội thoại.");
                return ESP_OK;
            }
        }
        cJSON_AddBoolToObject(root, "session_ready", GeminiLiveProtocol::IsSessionReady());
        cJSON_AddStringToObject(root, "pending", pending.c_str());
        cJSON_AddNumberToObject(root, "pending_time_ms", static_cast<double>(pending_time_ms));
        SendJson(req, root);
        return ESP_OK;
    }
    if (!IsSameOriginBrowserRequest(req)) {
        SendError(req, "403 Forbidden", "Yêu cầu gửi tin nhắn không cùng nguồn Web Admin.");
        return ESP_OK;
    }
    if (IsOtaBusy()) {
        SendError(req, "409 Conflict", "Không thể gửi tin nhắn trong khi OTA đang chạy.");
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > 2048) {
        SendError(req, "400 Bad Request", "Tin nhắn không hợp lệ hoặc vượt giới hạn.");
        return ESP_OK;
    }
    std::string body(static_cast<size_t>(req->content_len), '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) {
            SendError(req, "400 Bad Request", "Không nhận đủ dữ liệu tin nhắn.");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    std::fill(body.begin(), body.end(), '\0');
    const cJSON* message_item = cJSON_IsObject(root)
        ? cJSON_GetObjectItemCaseSensitive(root, "message") : nullptr;
    if (!cJSON_IsString(message_item) || !message_item->valuestring) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Thiếu nội dung tin nhắn hợp lệ.");
        return ESP_OK;
    }
    std::string message = message_item->valuestring;
    cJSON_Delete(root);
    const auto first = std::find_if_not(message.begin(), message.end(),
        [](unsigned char ch) { return std::isspace(ch); });
    const auto last = std::find_if_not(message.rbegin(), message.rend(),
        [](unsigned char ch) { return std::isspace(ch); }).base();
    message = first < last ? std::string(first, last) : std::string();
    if (message.empty() || message.size() > kMaxGeminiChatMessageBytes) {
        SendError(req, "400 Bad Request", "Tin nhắn phải có từ 1 đến 1024 bytes.");
        return ESP_OK;
    }
    if (!GeminiLiveProtocol::SendUserTextMessage(message)) {
        SendError(req, "409 Conflict", "Gemini Live chưa sẵn sàng. Hãy đánh thức Gemini và chờ phiên kết nối hoàn tất.");
        return ESP_OK;
    }
    {
        std::lock_guard<std::mutex> lock(gemini_chat_mutex);
        PushGeminiChatEntryLocked("user", message);
    }
    cJSON* response = cJSON_CreateObject();
    if (!response) {
        SendError(req, "500 Internal Server Error", "Không đủ bộ nhớ để xác nhận tin nhắn.");
        return ESP_OK;
    }
    cJSON_AddBoolToObject(response, "accepted", true);
    cJSON_AddStringToObject(response, "message", "Đã gửi tin nhắn đến phiên Gemini Live.");
    SendJson(req, response, "202 Accepted");
    return ESP_OK;
}

esp_err_t MemoryHandler(httpd_req_t* req) {
    if (req->method == HTTP_GET) {
        if (!LongTermMemory::IsReady()) {
            SendError(req, "503 Service Unavailable", "Bộ nhớ dài hạn chưa sẵn sàng.");
            return ESP_OK;
        }
        std::vector<LongTermMemoryRecord> records;
        const esp_err_t result = LongTermMemory::ReadAll(records);
        if (result != ESP_OK) {
            SendError(req, "500 Internal Server Error", esp_err_to_name(result));
            return ESP_OK;
        }
        cJSON* root = cJSON_CreateObject();
        cJSON* array = cJSON_CreateArray();
        if (root == nullptr || array == nullptr) {
            cJSON_Delete(root); cJSON_Delete(array);
            SendError(req, "500 Internal Server Error", "Không đủ bộ nhớ để tạo danh sách.");
            return ESP_OK;
        }
        cJSON_AddBoolToObject(root, "ready", true);
        cJSON_AddNumberToObject(root, "count", static_cast<double>(records.size()));
        for (const auto& record : records) {
            cJSON* item = cJSON_CreateObject();
            if (item == nullptr ||
                cJSON_AddStringToObject(item, "key", record.key.c_str()) == nullptr ||
                cJSON_AddStringToObject(item, "kind", record.kind.c_str()) == nullptr ||
                cJSON_AddStringToObject(item, "value", record.value.c_str()) == nullptr ||
                cJSON_AddStringToObject(item, "source", record.source.c_str()) == nullptr ||
                cJSON_AddNumberToObject(item, "created_at", static_cast<double>(record.created_at)) == nullptr ||
                cJSON_AddNumberToObject(item, "updated_at", static_cast<double>(record.updated_at)) == nullptr ||
                !cJSON_AddItemToArray(array, item)) {
                cJSON_Delete(item); cJSON_Delete(array); cJSON_Delete(root);
                SendError(req, "500 Internal Server Error", "Không thể tạo bản ghi bộ nhớ.");
                return ESP_OK;
            }
        }
        cJSON_AddItemToObject(root, "records", array);
        LongTermMemoryRecallStatus recall;
        LongTermMemory::GetRecallStatus(recall);
        cJSON_AddBoolToObject(root, "recall_attempted", recall.attempted);
        cJSON_AddStringToObject(root, "last_recall_query", recall.query.c_str());
        cJSON_AddNumberToObject(root, "last_recall_matches", static_cast<double>(recall.match_count));
        cJSON_AddNumberToObject(root, "last_recall_uptime_ms", static_cast<double>(recall.uptime_ms));
        SendJson(req, root);
        return ESP_OK;
    }

    if (!IsSameOriginBrowserRequest(req)) {
        SendError(req, "403 Forbidden", "Yêu cầu chỉnh sửa bộ nhớ không cùng nguồn.");
        return ESP_OK;
    }
    if (IsOtaBusy()) {
        SendError(req, "409 Conflict", "Không chỉnh sửa bộ nhớ trong khi OTA đang chạy.");
        return ESP_OK;
    }
    if (!LongTermMemory::IsReady()) {
        SendError(req, "503 Service Unavailable", "Bộ nhớ dài hạn chưa sẵn sàng.");
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > 2048) {
        SendError(req, "400 Bad Request", "Dữ liệu bộ nhớ không hợp lệ hoặc vượt giới hạn.");
        return ESP_OK;
    }
    std::string body(static_cast<size_t>(req->content_len), '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) {
            SendError(req, "400 Bad Request", "Không nhận đủ dữ liệu bộ nhớ.");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    std::fill(body.begin(), body.end(), '\0');
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "JSON bộ nhớ không hợp lệ.");
        return ESP_OK;
    }
    auto string_value = [root](const char* name) -> std::string {
        const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, name);
        return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
    };
    const std::string action = string_value("action");
    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (action == "delete") {
        result = LongTermMemory::Remove(string_value("key"));
    } else if (action == "upsert") {
        LongTermMemoryRecord record;
        record.key = string_value("key");
        record.kind = string_value("kind");
        record.value = string_value("value");
        record.source = "manual";
        result = LongTermMemory::Upsert(record);
    }
    cJSON_Delete(root);
    if (result != ESP_OK) {
        const char* status = result == ESP_ERR_NOT_FOUND ? "404 Not Found" :
            (result == ESP_ERR_NO_MEM ? "507 Insufficient Storage" : "400 Bad Request");
        SendError(req, status, esp_err_to_name(result));
        return ESP_OK;
    }
    cJSON* response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "success", true);
    cJSON_AddStringToObject(response, "message",
        action == "delete" ? "Đã xóa bản ghi bộ nhớ." : "Đã lưu bản ghi bộ nhớ.");
    SendJson(req, response);
    return ESP_OK;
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

esp_err_t WifiScanHandler(httpd_req_t* req) {
    if (!IsSameOriginBrowserRequest(req)) {
        SendError(req, "403 Forbidden", "Cross-origin Wi-Fi scan rejected");
        return ESP_OK;
    }

    auto& wifi = WifiManager::GetInstance();
    const size_t query_length = httpd_req_get_url_query_len(req);
    if (query_length > 128) {
        SendError(req, "400 Bad Request", "Wi-Fi scan query is too long");
        return ESP_OK;
    }
    std::vector<char> query(query_length + 1, '\0');
    char probe[8]{};
    if (query_length > 0 &&
        httpd_req_get_url_query_str(req, query.data(), query.size()) == ESP_OK) {
        httpd_query_key_value(query.data(), "probe", probe, sizeof(probe));
    }
    if (std::strcmp(probe, "1") == 0) {
        cJSON* root = cJSON_CreateObject();
        cJSON_AddBoolToObject(root, "available", wifi.IsConnected());
        cJSON_AddBoolToObject(root, "connected", wifi.IsConnected());
        cJSON_AddStringToObject(root, "mode", "station");
        if (!wifi.IsConnected()) {
            SendJson(req, root, "503 Service Unavailable");
        } else {
            SendJson(req, root);
        }
        return ESP_OK;
    }

    std::unique_lock<std::mutex> operation_lock(ota_mutex, std::try_to_lock);
    if (!operation_lock.owns_lock() || wifi_reconnect_pending.load()) {
        SendError(req, "409 Conflict", "Wi-Fi scan is paused while a firmware or network change is active.");
        return ESP_OK;
    }
    if (!wifi.IsConnected()) {
        SendError(req, "409 Conflict", "ESP32 is not connected to a Wi-Fi network.");
        return ESP_OK;
    }
    if (IsGeminiTransportBusy() || IsXiaozhiAudioBusy()) {
        SendError(req, "409 Conflict", "Wait until Gemini audio is idle before scanning Wi-Fi.");
        return ESP_OK;
    }

    std::vector<wifi_ap_record_t> access_points;
    const esp_err_t result = WifiStation::ScanAccessPoints(access_points);
    if (result != ESP_OK) {
        SendError(req, "503 Service Unavailable", esp_err_to_name(result));
        return ESP_OK;
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "support_5g", false);
    cJSON* aps = cJSON_AddArrayToObject(root, "aps");
    for (const auto& ap : access_points) {
        const size_t ssid_length = strnlen(reinterpret_cast<const char*>(ap.ssid), sizeof(ap.ssid));
        if (ssid_length == 0) continue;
        cJSON* item = cJSON_CreateObject();
        const std::string ssid(reinterpret_cast<const char*>(ap.ssid), ssid_length);
        cJSON_AddStringToObject(item, "ssid", ssid.c_str());
        cJSON_AddNumberToObject(item, "rssi", ap.rssi);
        cJSON_AddNumberToObject(item, "authmode", static_cast<int>(ap.authmode));
        cJSON_AddNumberToObject(item, "channel", ap.primary);
        cJSON_AddItemToArray(aps, item);
    }
    SendJson(req, root);
    return ESP_OK;
}

void WifiReconnectTask(void*) {
    vTaskDelay(pdMS_TO_TICKS(1800));
    auto& wifi = WifiManager::GetInstance();
    {
        // Serialize the station restart against OTA without changing OTA behavior.
        std::lock_guard<std::mutex> operation_lock(ota_mutex);
        wifi.StopStation();
        vTaskDelay(pdMS_TO_TICKS(250));
        wifi.StartStation();
    }
    // Keep Wi-Fi/BLE scan controls paused until station reconnection settles.
    for (int attempt = 0; attempt < 60 && !wifi.IsConnected(); ++attempt) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    wifi_reconnect_pending.store(false);
    vTaskDelete(nullptr);
}

esp_err_t WifiConfigPostHandler(httpd_req_t* req) {
    if (!IsSameOriginBrowserRequest(req)) {
        SendError(req, "403 Forbidden", "Same-origin browser request required");
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > 256) {
        SendError(req, "400 Bad Request", "Invalid Wi-Fi configuration size");
        return ESP_OK;
    }

    std::unique_lock<std::mutex> operation_lock(ota_mutex, std::try_to_lock);
    if (!operation_lock.owns_lock() || wifi_reconnect_pending.load()) {
        SendError(req, "409 Conflict", "Wi-Fi settings cannot be changed during another firmware or network operation.");
        return ESP_OK;
    }
    auto& wifi = WifiManager::GetInstance();
    if (!wifi.IsConnected()) {
        SendError(req, "409 Conflict", "ESP32 must be connected before changing its station network.");
        return ESP_OK;
    }
    if (IsGeminiTransportBusy() || IsXiaozhiAudioBusy()) {
        SendError(req, "409 Conflict", "Wait until XiaoZhi/Gemini audio is idle before changing Wi-Fi.");
        return ESP_OK;
    }

    char body[257]{};
    size_t received = 0;
    while (received < static_cast<size_t>(req->content_len)) {
        const int count = httpd_req_recv(req, body + received,
                                         static_cast<size_t>(req->content_len) - received);
        if (count <= 0) {
            std::fill(body, body + sizeof(body), '\0');
            SendError(req, "400 Bad Request", "Could not read the complete Wi-Fi configuration.");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }

    cJSON* root = cJSON_ParseWithLength(body, received);
    std::fill(body, body + sizeof(body), '\0');
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Invalid Wi-Fi configuration JSON.");
        return ESP_OK;
    }

    cJSON* ssid_item = cJSON_GetObjectItemCaseSensitive(root, "ssid");
    cJSON* password_item = cJSON_GetObjectItemCaseSensitive(root, "password");
    if (!cJSON_IsString(ssid_item) || ssid_item->valuestring == nullptr ||
        !cJSON_IsString(password_item) || password_item->valuestring == nullptr) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "SSID and password must be strings.");
        return ESP_OK;
    }

    const size_t ssid_length = std::strlen(ssid_item->valuestring);
    const size_t password_length = std::strlen(password_item->valuestring);
    if (ssid_length == 0 || ssid_length > 32 || password_length > 64) {
        std::fill(password_item->valuestring,
                  password_item->valuestring + password_length, '\0');
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "SSID must be 1-32 bytes and password must be at most 64 bytes.");
        return ESP_OK;
    }

    const std::string ssid(ssid_item->valuestring, ssid_length);
    std::string password(password_item->valuestring, password_length);
    std::fill(password_item->valuestring,
              password_item->valuestring + password_length, '\0');
    cJSON_Delete(root);

    // SsidManager keeps the new network first and retains the existing saved
    // networks as fallback candidates. It never logs the password.
    SsidManager::GetInstance().AddSsidCandidate(ssid, password, 0);
    std::fill(password.begin(), password.end(), '\0');

    bool expected_pending = false;
    if (!wifi_reconnect_pending.compare_exchange_strong(expected_pending, true)) {
        SendError(req, "409 Conflict", "A Wi-Fi network change is already pending.");
        return ESP_OK;
    }
    if (xTaskCreate(WifiReconnectTask, "wifi_reconnect", 4096, nullptr, 4, nullptr) != pdPASS) {
        wifi_reconnect_pending.store(false);
        SendError(req, "503 Service Unavailable",
                  "Wi-Fi credentials were saved, but automatic reconnection could not be scheduled. Restart the ESP32 to apply them.");
        return ESP_OK;
    }

    cJSON* response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "success", true);
    cJSON_AddStringToObject(response, "message",
        "New Wi-Fi network saved. ESP32 will reconnect; previously saved networks remain available as fallback.");
    SendJson(req, response, "202 Accepted");
    return ESP_OK;
}

esp_err_t BluetoothStatusHandler(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "enabled", false);
    cJSON_AddBoolToObject(root, "initialized", false);
    cJSON_AddBoolToObject(root, "ready", false);
    cJSON_AddBoolToObject(root, "scanning", false);
    cJSON_AddNumberToObject(root, "device_count", 0);
    cJSON_AddNumberToObject(root, "last_error", ESP_ERR_NOT_SUPPORTED);
    cJSON_AddStringToObject(root, "state", "disabled");
    cJSON_AddStringToObject(root, "message", "Bluetooth đang tạm ngừng trong firmware này.");
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t BluetoothDevicesHandler(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "enabled", false);
    cJSON_AddStringToObject(root, "state", "disabled");
    cJSON_AddStringToObject(root, "message", "Bluetooth đang tạm ngừng; không có dữ liệu quét.");
    cJSON_AddArrayToObject(root, "devices");
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t BluetoothScanStartHandler(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "success", false);
    cJSON_AddBoolToObject(root, "enabled", false);
    cJSON_AddStringToObject(root, "state", "disabled");
    cJSON_AddStringToObject(root, "message", "Bluetooth đang tạm ngừng; firmware không khởi tạo BLE.");
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t BluetoothScanStopHandler(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "success", false);
    cJSON_AddBoolToObject(root, "enabled", false);
    cJSON_AddStringToObject(root, "state", "disabled");
    cJSON_AddStringToObject(root, "message", "Bluetooth đang tạm ngừng; không có phiên quét để dừng.");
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

esp_err_t WakeWordSensitivityHandler(httpd_req_t* req) {
    constexpr uint8_t kDefaultSensitivity = 7;
    auto read_sensitivity = []() -> uint8_t {
        nvs_handle_t handle{};
        uint8_t value = kDefaultSensitivity;
        if (nvs_open("wake_word", NVS_READONLY, &handle) == ESP_OK) {
            if (nvs_get_u8(handle, "sensitivity", &value) != ESP_OK ||
                value < 1 || value > 10) value = kDefaultSensitivity;
            nvs_close(handle);
        }
        return value;
    };
    if (req->method == HTTP_GET) {
        cJSON* response = cJSON_CreateObject();
        cJSON_AddNumberToObject(response, "sensitivity", read_sensitivity());
        cJSON_AddNumberToObject(response, "minimum", 1);
        cJSON_AddNumberToObject(response, "maximum", 10);
        SendJson(req, response);
        return ESP_OK;
    }
    if (req->method != HTTP_POST || !IsSameOriginBrowserRequest(req)) {
        SendError(req, "403 Forbidden", "Yêu cầu điều chỉnh độ nhạy không hợp lệ.");
        return ESP_OK;
    }
    if (IsOtaBusy()) {
        SendError(req, "409 Conflict", "Không thể đổi độ nhạy trong khi OTA đang chạy.");
        return ESP_OK;
    }
    if (req->content_len == 0 || req->content_len > 256) {
        SendError(req, "400 Bad Request", "Dữ liệu độ nhạy không hợp lệ.");
        return ESP_OK;
    }
    std::vector<char> body(static_cast<size_t>(req->content_len) + 1, '\0');
    size_t received = 0;
    while (received < static_cast<size_t>(req->content_len)) {
        const int count = httpd_req_recv(req, body.data() + received,
                                         static_cast<size_t>(req->content_len) - received);
        if (count <= 0) {
            SendError(req, "400 Bad Request", "Không nhận đủ dữ liệu độ nhạy.");
            return ESP_OK;
        }
        received += static_cast<size_t>(count);
    }
    cJSON* root = cJSON_Parse(body.data());
    cJSON* sensitivity_json = root ? cJSON_GetObjectItemCaseSensitive(root, "sensitivity") : nullptr;
    if (!cJSON_IsNumber(sensitivity_json) || sensitivity_json->valuedouble != sensitivity_json->valueint ||
        sensitivity_json->valueint < 1 || sensitivity_json->valueint > 10) {
        if (root) cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Độ nhạy phải từ 1 đến 10.");
        return ESP_OK;
    }
    const uint8_t sensitivity = static_cast<uint8_t>(sensitivity_json->valueint);
    cJSON_Delete(root);

    nvs_handle_t handle{};
    if (nvs_open("wake_word", NVS_READWRITE, &handle) != ESP_OK) {
        SendError(req, "500 Internal Server Error", "Không mở được cấu hình Wake Word trong NVS.");
        return ESP_OK;
    }
    esp_err_t result = nvs_set_u8(handle, "sensitivity", sensitivity);
    if (result == ESP_OK) result = nvs_commit(handle);
    uint8_t verified = 0;
    if (result == ESP_OK) result = nvs_get_u8(handle, "sensitivity", &verified);
    nvs_close(handle);
    if (result != ESP_OK || verified != sensitivity) {
        SendError(req, "500 Internal Server Error", "Không xác minh được độ nhạy sau khi lưu NVS.");
        return ESP_OK;
    }

    // MultiNet6 exposes set_det_threshold() at runtime. Higher UI sensitivity
    // maps to a lower probability threshold; the audio engine serializes this
    // update against the active detect() call.
    const float threshold = 0.50f - static_cast<float>(sensitivity - 1) * 0.05f;
    const bool applied = Application::GetInstance().GetAudioService().SetWakeWordThreshold(threshold);
    cJSON* response = cJSON_CreateObject();
    cJSON_AddNumberToObject(response, "sensitivity", sensitivity);
    cJSON_AddNumberToObject(response, "threshold", threshold);
    cJSON_AddBoolToObject(response, "applied", applied);
    cJSON_AddStringToObject(response, "message", applied
        ? "Đã lưu và áp dụng độ nhạy MultiNet6 ngay lập tức."
        : "Đã lưu độ nhạy. ESP32 sẽ áp dụng khi bộ nhận diện MultiNet6 khởi tạo.");
    SendJson(req, response);
    return ESP_OK;
}

esp_err_t WakeWordConfigHandler(httpd_req_t* req) {
    static constexpr const char* kDefaultPhrases[] = {
        "hi lily", "hey lily", "hello lily", "lily"
    };
    if (req->method == HTTP_GET) {
        cJSON* root = cJSON_CreateObject();
        cJSON_AddBoolToObject(root, "enabled", ReadWakeWordSetting("enabled") != 0);
        cJSON* phrases = nullptr;
        nvs_handle_t handle{};
        if (nvs_open("wake_word", NVS_READONLY, &handle) == ESP_OK) {
            size_t stored_size = 0;
            const esp_err_t size_result = nvs_get_str(handle, "phrases", nullptr, &stored_size);
            if ((size_result == ESP_OK || size_result == ESP_ERR_NVS_INVALID_LENGTH) && stored_size > 1 && stored_size <= 2048) {
                std::vector<char> stored(stored_size, '\0');
                if (nvs_get_str(handle, "phrases", stored.data(), &stored_size) == ESP_OK) {
                    cJSON* parsed = cJSON_Parse(stored.data());
                    if (cJSON_IsArray(parsed)) phrases = parsed;
                    else if (parsed) cJSON_Delete(parsed);
                }
            }
            nvs_close(handle);
        }
        if (!phrases) {
            phrases = cJSON_CreateArray();
            for (size_t i = 0; i < sizeof(kDefaultPhrases) / sizeof(kDefaultPhrases[0]); ++i) {
                cJSON* item = cJSON_CreateObject();
                cJSON_AddStringToObject(item, "phrase", kDefaultPhrases[i]);
                cJSON_AddBoolToObject(item, "enabled", ReadWakeWordSetting(
                    i == 0 ? "hi_lily" : i == 1 ? "hey_lily" : i == 2 ? "hello_lily" : "lily") != 0);
                cJSON_AddItemToArray(phrases, item);
            }
        }
        const char* legacy_keys[] = {"hi_lily", "hey_lily", "hello_lily", "lily"};
        for (size_t i = 0; i < sizeof(kDefaultPhrases) / sizeof(kDefaultPhrases[0]); ++i) {
            bool phrase_on = false;
            for (int j = 0; phrases && j < cJSON_GetArraySize(phrases); ++j) {
                const cJSON* item = cJSON_GetArrayItem(phrases, j);
                const cJSON* phrase = item ? cJSON_GetObjectItemCaseSensitive(item, "phrase") : nullptr;
                const cJSON* phrase_enabled = item ? cJSON_GetObjectItemCaseSensitive(item, "enabled") : nullptr;
                if (cJSON_IsString(phrase) && phrase->valuestring &&
                    std::strcmp(phrase->valuestring, kDefaultPhrases[i]) == 0) {
                    phrase_on = !phrase_enabled || cJSON_IsTrue(phrase_enabled);
                    break;
                }
            }
            cJSON_AddBoolToObject(root, legacy_keys[i], phrase_on);
        }
        cJSON_AddItemToObject(root, "phrases", phrases);
        SendJson(req, root); return ESP_OK;
    }
    if (!IsSameOrigin(req)) { SendError(req, "403 Forbidden", "Cross-origin request rejected"); return ESP_OK; }
    if (req->content_len <= 0 || req->content_len > 2048) {
        SendError(req, "400 Bad Request", "Wake Word config body không hợp lệ"); return ESP_OK;
    }
    std::unique_lock<std::mutex> lock(ota_mutex, std::try_to_lock);
    // Keep the OTA/Assets Flash mutex and active-audio guards. Do not reject a
    // save merely because Gemini's WebSocket remains connected while in Standby.
    if (!lock.owns_lock() || IsGeminiAudioBusy() || IsXiaozhiAudioBusy()) {
        SendError(req, "409 Conflict", "Không thể lưu Wake Word khi đang thiết lập kết nối, hội thoại âm thanh hoặc OTA. Hãy đợi ESP32 về Standby rồi thử lại.");
        return ESP_OK;
    }
    std::string body(static_cast<size_t>(req->content_len), '\0'); size_t received = 0;
    while (received < body.size()) {
        const int n = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (n <= 0) { SendError(req, "400 Bad Request", "Wake Word config body bị gián đoạn"); return ESP_OK; }
        received += static_cast<size_t>(n);
    }
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    std::fill(body.begin(), body.end(), '\0');
    if (!cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Wake Word config JSON không hợp lệ"); return ESP_OK;
    }
    const cJSON* enabled_item = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    if (!cJSON_IsBool(enabled_item)) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Thiếu trạng thái enabled hợp lệ"); return ESP_OK;
    }
    const bool globally_enabled = cJSON_IsTrue(enabled_item);
    const cJSON* submitted = cJSON_GetObjectItemCaseSensitive(root, "phrases");
    cJSON* normalized = cJSON_CreateArray();
    std::vector<std::string> seen;
    size_t enabled_count = 0;
    bool valid = normalized != nullptr;
    std::string validation_error = valid ? "" : "Không đủ RAM để xử lý danh sách từ đánh thức.";
    if (cJSON_IsArray(submitted)) {
        const int count = cJSON_GetArraySize(submitted);
        if (count > 16) { valid = false; validation_error = "Danh sách có " + std::to_string(count) + " cụm từ; giới hạn tối đa là 16."; }
        for (int i = 0; valid && i < count; ++i) {
            const cJSON* item = cJSON_GetArrayItem(submitted, i);
            const cJSON* phrase_item = item ? cJSON_GetObjectItemCaseSensitive(item, "phrase") : nullptr;
            const cJSON* phrase_enabled = item ? cJSON_GetObjectItemCaseSensitive(item, "enabled") : nullptr;
            if (!cJSON_IsString(phrase_item) || !cJSON_IsBool(phrase_enabled)) {
                valid = false; validation_error = "Mục thứ " + std::to_string(i + 1) + " thiếu phrase dạng chuỗi hoặc enabled dạng boolean."; break;
            }
            const std::string raw_phrase = phrase_item->valuestring ? phrase_item->valuestring : "";
            std::string phrase;
            phrase.reserve(raw_phrase.size());
            bool pending_space = false, has_letter = false;
            for (unsigned char c : raw_phrase) {
                if (std::isspace(c)) {
                    if (!phrase.empty()) pending_space = true;
                    continue;
                }
                if (pending_space) { phrase.push_back(' '); pending_space = false; }
                if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
                if (c >= 'a' && c <= 'z') has_letter = true;
                else if (c < '0' || c > '9') {
                    valid = false; validation_error = "Cụm từ thứ " + std::to_string(i + 1) + " chứa ký tự không hợp lệ; chỉ dùng chữ cái tiếng Anh, số và khoảng trắng."; break;
                }
                phrase.push_back(static_cast<char>(c));
            }
            if (!valid) break;
            if (phrase.size() < 2 || phrase.size() > 48 || !has_letter) {
                valid = false; validation_error = "Cụm từ thứ " + std::to_string(i + 1) + " phải dài 2–48 ký tự và có ít nhất một chữ cái tiếng Anh."; break;
            }
            const bool phrase_on = cJSON_IsTrue(phrase_enabled);
            const auto duplicate = std::find(seen.begin(), seen.end(), phrase);
            if (duplicate != seen.end()) {
                bool is_builtin = false;
                for (const char* default_phrase : kDefaultPhrases) {
                    if (phrase == default_phrase) { is_builtin = true; break; }
                }
                if (is_builtin) {
                    // Tolerate legacy duplicate spellings of built-in Lily defaults.
                    // Keep one canonical entry and preserve an enabled duplicate.
                    const size_t duplicate_index = static_cast<size_t>(duplicate - seen.begin());
                    cJSON* existing = cJSON_GetArrayItem(normalized, static_cast<int>(duplicate_index));
                    cJSON* existing_enabled = existing
                        ? cJSON_GetObjectItemCaseSensitive(existing, "enabled") : nullptr;
                    if (existing_enabled && phrase_on && !cJSON_IsTrue(existing_enabled)) {
                        existing_enabled->type = cJSON_True;
                        ++enabled_count;
                    }
                    continue;
                }
                valid = false; validation_error = "Cụm từ bị trùng sau khi chuẩn hóa: " + phrase + "."; break;
            }
            seen.push_back(phrase);
            if (phrase_on) ++enabled_count;
            cJSON* normalized_item = cJSON_CreateObject();
            if (!normalized_item) { valid = false; validation_error = "Không đủ RAM để tạo mục từ đánh thức."; break; }
            cJSON_AddStringToObject(normalized_item, "phrase", phrase.c_str());
            cJSON_AddBoolToObject(normalized_item, "enabled", phrase_on);
            cJSON_AddItemToArray(normalized, normalized_item);
        }
    } else if (submitted == nullptr) {
        // Backward compatibility with the previous four-checkbox Web Admin payload.
        for (size_t i = 0; i < sizeof(kDefaultPhrases) / sizeof(kDefaultPhrases[0]); ++i) {
            const char* key = i == 0 ? "hi_lily" : i == 1 ? "hey_lily" : i == 2 ? "hello_lily" : "lily";
            const cJSON* old_value = cJSON_GetObjectItemCaseSensitive(root, key);
            const bool phrase_on = cJSON_IsTrue(old_value);
            if (phrase_on) ++enabled_count;
            cJSON* normalized_item = cJSON_CreateObject();
            if (!normalized_item) { valid = false; validation_error = "Không đủ RAM để tạo danh sách tương thích."; break; }
            cJSON_AddStringToObject(normalized_item, "phrase", kDefaultPhrases[i]);
            cJSON_AddBoolToObject(normalized_item, "enabled", phrase_on);
            cJSON_AddItemToArray(normalized, normalized_item);
        }
    } else {
        valid = false; validation_error = "Trường phrases phải là một mảng JSON.";
    }
    if (valid && globally_enabled && enabled_count == 0) {
        valid = false; validation_error = "Đã bật nhận diện Standby nhưng không có cụm từ nào được bật.";
    }
    if (!valid) {
        cJSON_Delete(normalized);
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", validation_error.empty() ? "Cấu hình Wake Word không hợp lệ." : validation_error.c_str()); return ESP_OK;
    }
    char* serialized = cJSON_PrintUnformatted(normalized);
    const size_t serialized_size = serialized ? std::strlen(serialized) : 0;
    if (!serialized || serialized_size > 1800) {
        if (serialized) cJSON_free(serialized);
        cJSON_Delete(normalized);
        cJSON_Delete(root);
        SendError(req, "413 Content Too Large", "Danh sách từ đánh thức vượt giới hạn lưu trữ."); return ESP_OK;
    }
    nvs_handle_t handle{};
    esp_err_t result = nvs_open("wake_word", NVS_READWRITE, &handle);
    if (result == ESP_OK) result = nvs_set_u8(handle, "enabled", globally_enabled ? 1 : 0);
    if (result == ESP_OK) result = nvs_set_str(handle, "phrases", serialized);
    const char* legacy_keys[] = {"hi_lily", "hey_lily", "hello_lily", "lily"};
    for (size_t i = 0; result == ESP_OK && i < sizeof(kDefaultPhrases) / sizeof(kDefaultPhrases[0]); ++i) {
        bool phrase_on = false;
        for (int j = 0; j < cJSON_GetArraySize(normalized); ++j) {
            const cJSON* item = cJSON_GetArrayItem(normalized, j);
            const cJSON* phrase = item ? cJSON_GetObjectItemCaseSensitive(item, "phrase") : nullptr;
            const cJSON* phrase_enabled = item ? cJSON_GetObjectItemCaseSensitive(item, "enabled") : nullptr;
            if (cJSON_IsString(phrase) && std::strcmp(phrase->valuestring, kDefaultPhrases[i]) == 0) {
                phrase_on = cJSON_IsTrue(phrase_enabled);
                break;
            }
        }
        result = nvs_set_u8(handle, legacy_keys[i], phrase_on ? 1 : 0);
    }
    if (result == ESP_OK) result = nvs_commit(handle);
    if (handle) nvs_close(handle);
    const std::string expected_serialized(serialized);
    cJSON_free(serialized);
    cJSON_Delete(normalized);
    cJSON_Delete(root);
    if (result != ESP_OK) {
        const std::string detail = std::string("Ghi cấu hình Wake Word vào NVS thất bại: ") + esp_err_to_name(result) + ".";
        SendError(req, "500 Internal Server Error", detail.c_str()); return ESP_OK;
    }

    // Read-after-write verification ensures both the master switch and phrase list
    // actually survived the NVS transaction before reporting success.
    nvs_handle_t verify{};
    result = nvs_open("wake_word", NVS_READONLY, &verify);
    uint8_t stored_enabled = 0;
    size_t stored_length = 0;
    if (result == ESP_OK) result = nvs_get_u8(verify, "enabled", &stored_enabled);
    if (result == ESP_OK) {
        const esp_err_t length_result = nvs_get_str(verify, "phrases", nullptr, &stored_length);
        if (length_result != ESP_ERR_NVS_INVALID_LENGTH && length_result != ESP_OK) result = length_result;
    }
    std::vector<char> stored_phrases;
    if (result == ESP_OK && stored_length > 1 && stored_length <= 2048) {
        stored_phrases.resize(stored_length, '\0');
        result = nvs_get_str(verify, "phrases", stored_phrases.data(), &stored_length);
    } else if (result == ESP_OK) {
        result = ESP_ERR_NVS_INVALID_LENGTH;
    }
    if (verify) nvs_close(verify);
    if (result != ESP_OK || stored_enabled != (globally_enabled ? 1 : 0)) {
        const std::string detail = std::string("Đã ghi nhưng đọc xác minh NVS thất bại: ") + esp_err_to_name(result) + ".";
        SendError(req, "500 Internal Server Error", detail.c_str()); return ESP_OK;
    }
    cJSON* verified_phrases = cJSON_Parse(stored_phrases.data());
    char* verified_json = verified_phrases ? cJSON_PrintUnformatted(verified_phrases) : nullptr;
    cJSON* expected_phrases = cJSON_Parse(expected_serialized.c_str());
    char* expected_json = expected_phrases ? cJSON_PrintUnformatted(expected_phrases) : nullptr;
    const bool phrases_match = verified_json && expected_json && std::strcmp(verified_json, expected_json) == 0;
    if (verified_json) cJSON_free(verified_json);
    if (expected_json) cJSON_free(expected_json);
    if (verified_phrases) cJSON_Delete(verified_phrases);
    if (expected_phrases) cJSON_Delete(expected_phrases);
    if (!phrases_match) {
        SendError(req, "500 Internal Server Error", "NVS đã ghi nhưng danh sách đọc lại không khớp dữ liệu vừa lưu.");
        return ESP_OK;
    }
    cJSON* response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "message", "Đã lưu và đọc xác minh cấu hình Wake Word trong NVS. Các thay đổi nhận diện có hiệu lực sau khi khởi động lại ESP32.");
    cJSON_AddBoolToObject(response, "enabled", globally_enabled);
    SendJson(req, response); return ESP_OK;
}


esp_err_t AssetsUploadDiagnosticsHandler(httpd_req_t* req) {
    AssetsUploadDiagnosticState snapshot;
    {
        std::lock_guard<std::mutex> lock(assets_upload_diag_mutex);
        snapshot = assets_upload_diag;
    }
    const uint64_t now_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    const uint64_t elapsed_ms = snapshot.started_ms && now_ms >= snapshot.started_ms
        ? now_ms - snapshot.started_ms : 0;
    const uint64_t last_receive_age_ms = snapshot.last_receive_ms && now_ms >= snapshot.last_receive_ms
        ? now_ms - snapshot.last_receive_ms : 0;
    wifi_ap_record_t ap_info{};
    const bool wifi_connected = esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK;

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "attempted", snapshot.attempted);
    cJSON_AddBoolToObject(root, "in_progress", snapshot.in_progress);
    cJSON_AddStringToObject(root, "stage", snapshot.stage.c_str());
    cJSON_AddStringToObject(root, "result", snapshot.result.c_str());
    cJSON_AddStringToObject(root, "handler_return", snapshot.handler_return.c_str());
    cJSON_AddNumberToObject(root, "request_bytes", static_cast<double>(snapshot.request_bytes));
    cJSON_AddNumberToObject(root, "bytes_received", static_cast<double>(snapshot.bytes_received));
    cJSON_AddNumberToObject(root, "bytes_written", static_cast<double>(snapshot.bytes_written));
    cJSON_AddNumberToObject(root, "recv_timeout_count", snapshot.recv_timeout_count);
    cJSON_AddNumberToObject(root, "max_consecutive_timeouts", snapshot.max_consecutive_timeouts);
    cJSON_AddNumberToObject(root, "last_recv_result", snapshot.last_recv_result);
    cJSON_AddNumberToObject(root, "last_recv_errno", snapshot.last_recv_errno);
    cJSON_AddNumberToObject(root, "last_recv_socket_error", snapshot.last_recv_socket_error);
    cJSON_AddNumberToObject(root, "last_recv_socket_fd", snapshot.last_recv_socket_fd);
    cJSON_AddStringToObject(root, "last_recv_error_class", snapshot.last_recv_error_class.c_str());
    cJSON_AddNumberToObject(root, "elapsed_ms", static_cast<double>(elapsed_ms));
    cJSON_AddNumberToObject(root, "last_receive_age_ms", static_cast<double>(last_receive_age_ms));
    cJSON_AddNumberToObject(root, "receive_gap_ms", static_cast<double>(snapshot.receive_gap_ms));
    cJSON_AddNumberToObject(root, "last_erase_ms", snapshot.last_erase_ms);
    cJSON_AddNumberToObject(root, "max_erase_ms", snapshot.max_erase_ms);
    cJSON_AddNumberToObject(root, "total_erase_ms", static_cast<double>(snapshot.total_erase_ms));
    cJSON_AddNumberToObject(root, "last_write_ms", snapshot.last_write_ms);
    cJSON_AddNumberToObject(root, "max_write_ms", snapshot.max_write_ms);
    cJSON_AddNumberToObject(root, "total_write_ms", static_cast<double>(snapshot.total_write_ms));
    cJSON_AddNumberToObject(root, "free_heap", snapshot.free_heap);
    cJSON_AddNumberToObject(root, "largest_free_block", snapshot.largest_free_block);
    cJSON_AddNumberToObject(root, "http_stack_high_water_bytes", snapshot.http_stack_high_water_bytes);
    cJSON_AddStringToObject(root, "active_slot", ReadAssetsActiveSlot() == 0 ? "A" : "B");
    cJSON_AddBoolToObject(root, "wifi_connected", wifi_connected);
    cJSON_AddNumberToObject(root, "wifi_rssi", wifi_connected ? ap_info.rssi : 0);
    cJSON_AddNumberToObject(root, "wifi_disconnect_reason", assets_last_wifi_disconnect_reason.load());
    cJSON_AddNumberToObject(root, "reset_reason", static_cast<int>(esp_reset_reason()));
    cJSON_AddStringToObject(root, "browser_progress_note",
        "Browser upload percentage is not ESP32 received/written progress.");
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t AssetsUploadHandler(httpd_req_t* req) {
    const int64_t upload_started_us = esp_timer_get_time();
    const size_t image_size = req->content_len > 0 ? static_cast<size_t>(req->content_len) : 0;
    BeginAssetsUploadDiagnostic(image_size);
    if (!IsSameOrigin(req)) {
        FinishAssetsUploadDiagnostic("origin_rejected", "preflight", "ESP_OK", 0, 0);
        SendError(req, "403 Forbidden", "Cross-origin request rejected"); return ESP_OK;
    }
    if (image_size < 64 || image_size > kAssetsSlotSize) {
        FinishAssetsUploadDiagnostic("invalid_size", "preflight", "ESP_OK", 0, 0);
        SendError(req, "413 Content Too Large", "Assets BIN phải lớn hơn 64 bytes và không vượt quá 4 MiB."); return ESP_OK;
    }
    std::unique_lock<std::mutex> lock(ota_mutex, std::try_to_lock);
    if (!lock.owns_lock() || IsGeminiTransportBusy() || IsXiaozhiAudioBusy()) {
        FinishAssetsUploadDiagnostic("device_busy", "preflight", "ESP_OK", 0, 0);
        SendError(req, "409 Conflict", "Chỉ cập nhật Assets khi Gemini/XiaoZhi đang rảnh và không có OTA khác."); return ESP_OK;
    }
    const esp_partition_t* partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "assets");
    if (!partition || partition->size < 2 * kAssetsSlotSize) {
        FinishAssetsUploadDiagnostic("assets_partition_missing", "preflight", "ESP_OK", 0, 0);
        SendError(req, "503 Service Unavailable", "Không tìm thấy Assets partition 8 MiB hỗ trợ A/B."); return ESP_OK;
    }

    // Validate the selected slot once. Only scan the fallback slot when the
    // selected slot is invalid; the previous flow redundantly rescanned slot A
    // and sometimes slot B before it had received the request body.
    uint8_t active = ReadAssetsActiveSlot();
    const uint8_t selected_slot = active;
    const bool selected_valid = ValidateAssetsSlot(partition, active, false);
    if (!selected_valid) {
        const uint8_t fallback = static_cast<uint8_t>(1 - active);
        const bool fallback_valid = ValidateAssetsSlot(partition, fallback, false);
        if (fallback_valid) {
            active = fallback;
            ESP_LOGW(TAG, "Assets selected slot %c invalid; preserving fallback slot %c",
                     selected_slot == 0 ? 'A' : 'B', active == 0 ? 'A' : 'B');
        } else {
            // If neither logical slot is valid, protect a legacy full-partition
            // image before writing slot B, which would overlap a legacy image >4 MiB.
            uint32_t legacy_header[3]{};
            if (esp_partition_read(partition, 0, legacy_header, sizeof(legacy_header)) == ESP_OK &&
                legacy_header[2] > 0 && 12ULL + legacy_header[2] > kAssetsSlotSize &&
                12ULL + legacy_header[2] <= partition->size) {
                FinishAssetsUploadDiagnostic("legacy_layout_blocked", "preflight", "ESP_OK", 0, 0);
                SendError(req, "409 Conflict", "Assets legacy hiện tại dùng quá 4 MiB; không thể chia slot A/B an toàn bằng OTA. Không có Flash nào bị thay đổi.");
                return ESP_OK;
            }
            ESP_LOGW(TAG, "Assets A/B preflight: neither logical slot passed validation");
        }
    }

    const uint8_t target = static_cast<uint8_t>(1 - active);
    const size_t target_offset = static_cast<size_t>(target) * kAssetsSlotSize;
    const uint64_t preflight_ms =
        static_cast<uint64_t>((esp_timer_get_time() - upload_started_us) / 1000);
    ESP_LOGI(TAG, "Assets upload begin: size=%u active=%c target=%c preflight=%llu ms free_heap=%u largest_block=%u",
             static_cast<unsigned>(image_size), active == 0 ? 'A' : 'B',
             target == 0 ? 'A' : 'B',
             static_cast<unsigned long long>(preflight_ms),
             static_cast<unsigned>(esp_get_free_heap_size()),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)));

    // Receive the complete BIN into PSRAM before touching Flash. Keeping HTTP
    // reception separate from sector erase/programming avoids holding the
    // request socket open while Flash operations run.
    constexpr size_t kAssetsEraseBlock = 4096;
    constexpr size_t kAssetsLogInterval = 256 * 1024;
    constexpr unsigned kMaxConsecutiveRecvTimeouts = 12; // HTTPD default recv timeout is 5 s.
    struct AssetsPsramBuffer {
        uint8_t* data;
        ~AssetsPsramBuffer() { if (data) heap_caps_free(data); }
    } upload_storage{
        static_cast<uint8_t*>(heap_caps_malloc(image_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))
    };
    if (!upload_storage.data) {
        ESP_LOGE(TAG, "Assets upload cannot allocate PSRAM staging buffer: size=%u free_psram=%u largest_psram_block=%u",
                 static_cast<unsigned>(image_size),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
        FinishAssetsUploadDiagnostic("psram_allocation_failed", "preflight", "ESP_OK", 0, 0);
        SendError(req, "503 Service Unavailable",
                  "Không đủ PSRAM để nhận trọn BIN an toàn. Flash và slot Assets đang hoạt động chưa bị thay đổi.");
        return ESP_OK;
    }

    // SPI flash programming uses an internal-RAM source buffer. Allocate it
    // explicitly instead of passing a PSRAM pointer to esp_partition_write().
    struct AssetsInternalBuffer {
        uint8_t* data;
        ~AssetsInternalBuffer() { if (data) heap_caps_free(data); }
    } flash_storage{
        static_cast<uint8_t*>(heap_caps_malloc(kAssetsEraseBlock, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT))
    };
    if (!flash_storage.data) {
        ESP_LOGE(TAG, "Assets upload cannot allocate internal Flash staging buffer");
        FinishAssetsUploadDiagnostic("flash_buffer_allocation_failed", "preflight", "ESP_OK", 0, 0);
        SendError(req, "503 Service Unavailable",
                  "Không đủ RAM nội bộ để ghi Assets an toàn. Flash và slot đang hoạt động chưa bị thay đổi.");
        return ESP_OK;
    }

    size_t remaining = image_size, bytes_received = 0, written = 0;
    size_t next_log_at = kAssetsLogInterval;
    size_t next_flash_log_at = kAssetsLogInterval;
    unsigned consecutive_timeouts = 0;
    SetAssetsUploadDiagnosticStage("receive");
    while (remaining > 0) {
        const size_t wanted = std::min(remaining, kAssetsEraseBlock);
        size_t received = 0;
        while (received < wanted) {
            const int n = httpd_req_recv(req,
                reinterpret_cast<char*>(upload_storage.data + bytes_received),
                wanted - received);
            // Capture errno before logging or diagnostic helpers can overwrite it.
            const int recv_errno = n < 0 ? errno : 0;
            int recv_socket_fd = -1;
            int recv_socket_error = 0;
            if (n < 0 && n != HTTPD_SOCK_ERR_TIMEOUT) {
                recv_socket_fd = httpd_req_to_sockfd(req);
                if (recv_socket_fd >= 0) {
                    socklen_t option_length = sizeof(recv_socket_error);
                    (void)getsockopt(recv_socket_fd, SOL_SOCKET, SO_ERROR,
                                     &recv_socket_error, &option_length);
                }
            }
            if (n == HTTPD_SOCK_ERR_TIMEOUT) {
                ++consecutive_timeouts;
                RecordAssetsUploadReceive(bytes_received, 0, n, true,
                                           recv_errno, recv_socket_error, recv_socket_fd);
                if (consecutive_timeouts <= kMaxConsecutiveRecvTimeouts) {
                    if (consecutive_timeouts == 1) {
                        ESP_LOGW(TAG, "Assets receive paused; retrying timeout (received=%u/%u)",
                                 static_cast<unsigned>(bytes_received),
                                 static_cast<unsigned>(image_size));
                    }
                    continue;
                }

                char message[192]{};
                std::snprintf(message, sizeof(message),
                    "Timeout khi nhận Assets: đã nhận %u/%u byte. Slot hoạt động %c chưa thay đổi.",
                    static_cast<unsigned>(bytes_received),
                    static_cast<unsigned>(image_size),
                    active == 0 ? 'A' : 'B');
                ESP_LOGE(TAG, "Assets receive timeout after %u/%u bytes; total=%llu ms",
                         static_cast<unsigned>(bytes_received),
                         static_cast<unsigned>(image_size),
                         static_cast<unsigned long long>((esp_timer_get_time() - upload_started_us) / 1000));
                FinishAssetsUploadDiagnostic("receive_timeout", "receive", "ESP_FAIL (HTTP session closed)",
                                             bytes_received, 0);
                SendError(req, "408 Request Timeout", message);
                return ESP_FAIL;
            }
            if (n <= 0) {
                ESP_LOGE(TAG, "Assets client disconnected/recv failed: recv=%d received=%u/%u",
                         n, static_cast<unsigned>(bytes_received),
                         static_cast<unsigned>(image_size));
                RecordAssetsUploadReceive(bytes_received, 0, n, false,
                                           recv_errno, recv_socket_error, recv_socket_fd);
                FinishAssetsUploadDiagnostic("receive_error", "receive", "ESP_FAIL (HTTP session closed)",
                                             bytes_received, 0);
                return ESP_FAIL;
            }

            consecutive_timeouts = 0;
            received += static_cast<size_t>(n);
            bytes_received += static_cast<size_t>(n);
            RecordAssetsUploadReceive(bytes_received, 0, n, false);
            if (bytes_received >= next_log_at) {
                ESP_LOGI(TAG, "Assets receive progress: received=%u/%u; Flash unchanged",
                         static_cast<unsigned>(bytes_received),
                         static_cast<unsigned>(image_size));
                next_log_at += kAssetsLogInterval;
            }
        }
        remaining -= received;
    }

    ESP_LOGI(TAG, "Assets body fully received into PSRAM: received=%u/%u; beginning inactive-slot Flash update",
             static_cast<unsigned>(bytes_received), static_cast<unsigned>(image_size));

    // The HTTP body is now complete. Erase and program the inactive A/B slot
    // only after the receive socket is no longer needed.
    remaining = image_size;
    SetAssetsUploadDiagnosticStage("erase");
    while (remaining > 0) {
        const size_t wanted = std::min(remaining, kAssetsEraseBlock);
        const size_t erase_size = kAssetsEraseBlock;
        const int64_t erase_started_us = esp_timer_get_time();
        esp_err_t result = esp_partition_erase_range(
            partition, target_offset + written, erase_size);
        const uint32_t erase_elapsed_ms = static_cast<uint32_t>(
            (esp_timer_get_time() - erase_started_us) / 1000);
        RecordAssetsUploadFlash(true, erase_elapsed_ms, bytes_received, written);
        if (result != ESP_OK) {
            ESP_LOGE(TAG, "Assets inactive-slot erase failed: offset=%u received=%u written=%u err=%s",
                     static_cast<unsigned>(written), static_cast<unsigned>(bytes_received),
                     static_cast<unsigned>(written), esp_err_to_name(result));
            char message[192]{};
            std::snprintf(message, sizeof(message),
                "Lỗi xóa Flash tại %u byte; đã nhận %u/%u byte, đã ghi %u byte. Slot hoạt động chưa thay đổi.",
                static_cast<unsigned>(written), static_cast<unsigned>(bytes_received),
                static_cast<unsigned>(image_size), static_cast<unsigned>(written));
            FinishAssetsUploadDiagnostic("flash_erase_error", "erase", "ESP_FAIL (HTTP session closed)",
                                         bytes_received, written);
            SendError(req, "500 Internal Server Error", message);
            return ESP_FAIL;
        }

        std::memcpy(flash_storage.data, upload_storage.data + written, wanted);
        SetAssetsUploadDiagnosticStage("write");
        const int64_t write_started_us = esp_timer_get_time();
        result = esp_partition_write(partition, target_offset + written,
                                     flash_storage.data, wanted);
        const uint32_t write_elapsed_ms = static_cast<uint32_t>(
            (esp_timer_get_time() - write_started_us) / 1000);
        RecordAssetsUploadFlash(false, write_elapsed_ms, bytes_received, written);
        if (result != ESP_OK) {
            ESP_LOGE(TAG, "Assets inactive-slot write failed: offset=%u received=%u written=%u err=%s",
                     static_cast<unsigned>(written), static_cast<unsigned>(bytes_received),
                     static_cast<unsigned>(written), esp_err_to_name(result));
            char message[192]{};
            std::snprintf(message, sizeof(message),
                "Lỗi ghi Flash tại %u byte; đã nhận %u/%u byte, đã ghi %u byte. Slot hoạt động chưa thay đổi.",
                static_cast<unsigned>(written), static_cast<unsigned>(bytes_received),
                static_cast<unsigned>(image_size), static_cast<unsigned>(written));
            FinishAssetsUploadDiagnostic("flash_write_error", "write", "ESP_FAIL (HTTP session closed)",
                                         bytes_received, written);
            SendError(req, "500 Internal Server Error", message);
            return ESP_FAIL;
        }
        written += wanted;
        remaining -= wanted;
        if (written >= next_flash_log_at) {
            ESP_LOGI(TAG, "Assets flash progress: erased_and_written=%u/%u bytes",
                     static_cast<unsigned>(written), static_cast<unsigned>(image_size));
            next_flash_log_at += kAssetsLogInterval;
        }
    }
    const uint64_t receive_write_ms =
        static_cast<uint64_t>((esp_timer_get_time() - upload_started_us) / 1000);
    ESP_LOGI(TAG, "Assets body complete: received=%u written=%u total=%u elapsed=%llu ms",
             static_cast<unsigned>(bytes_received), static_cast<unsigned>(written),
             static_cast<unsigned>(image_size),
             static_cast<unsigned long long>(receive_write_ms));

    SetAssetsUploadDiagnosticStage("validation");
    const int64_t validation_started_us = esp_timer_get_time();
    ESP_LOGI(TAG, "Assets validation started: slot=%c size=%u",
             target == 0 ? 'A' : 'B', static_cast<unsigned>(image_size));
    if (!ValidateAssetsSlot(partition, target, true, image_size)) {
        ESP_LOGE(TAG, "Assets validation failed: slot=%c received=%u written=%u validation_ms=%llu free_heap=%u largest_block=%u",
                 target == 0 ? 'A' : 'B',
                 static_cast<unsigned>(bytes_received), static_cast<unsigned>(written),
                 static_cast<unsigned long long>((esp_timer_get_time() - validation_started_us) / 1000),
                 static_cast<unsigned>(esp_get_free_heap_size()),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)));
        char message[224]{};
        std::snprintf(message, sizeof(message),
            "Đã nhận %u/%u byte và ghi %u byte; kiểm tra checksum/index/mn6_en/bốn câu Lily thất bại sau %llu ms. Slot hoạt động chưa thay đổi.",
            static_cast<unsigned>(bytes_received), static_cast<unsigned>(image_size),
            static_cast<unsigned>(written),
            static_cast<unsigned long long>((esp_timer_get_time() - validation_started_us) / 1000));
        FinishAssetsUploadDiagnostic("validation_failed", "validation", "ESP_OK",
                                     bytes_received, written);
        SendError(req, "422 Unprocessable Content", message);
        return ESP_OK;
    }
    const uint64_t validation_ms =
        static_cast<uint64_t>((esp_timer_get_time() - validation_started_us) / 1000);
    ESP_LOGI(TAG, "Assets validation passed: slot=%c elapsed=%llu ms",
             target == 0 ? 'A' : 'B', static_cast<unsigned long long>(validation_ms));

    if (!WriteAssetsActiveSlot(target)) {
        ESP_LOGE(TAG, "Assets NVS active-slot switch failed: old=%c target=%c",
                 active == 0 ? 'A' : 'B', target == 0 ? 'A' : 'B');
        char message[192]{};
        std::snprintf(message, sizeof(message),
            "Assets đã được xác minh (%u byte) nhưng NVS không xác nhận chuyển slot; slot hoạt động cũ vẫn được giữ.",
            static_cast<unsigned>(written));
        FinishAssetsUploadDiagnostic("nvs_switch_failed", "activation", "ESP_OK",
                                     bytes_received, written);
        SendError(req, "500 Internal Server Error", message);
        return ESP_OK;
    }
    ESP_LOGI(TAG, "Assets active slot committed: old=%c new=%c total=%llu ms",
             active == 0 ? 'A' : 'B', target == 0 ? 'A' : 'B',
             static_cast<unsigned long long>((esp_timer_get_time() - upload_started_us) / 1000));

    FinishAssetsUploadDiagnostic("success", "complete", "ESP_OK", bytes_received, written);
    char success_message[256]{};
    std::snprintf(success_message, sizeof(success_message),
        "Assets đã xác minh và kích hoạt thành công: %u/%u byte, slot %c; chuẩn bị %llu ms, ghi Flash %llu ms, xác minh %llu ms. ESP32 đang khởi động lại.",
        static_cast<unsigned>(written), static_cast<unsigned>(image_size),
        target == 0 ? 'A' : 'B',
        static_cast<unsigned long long>(preflight_ms),
        static_cast<unsigned long long>(receive_write_ms),
        static_cast<unsigned long long>(validation_ms));
    cJSON* response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "message", success_message);
    cJSON_AddStringToObject(response, "active_slot", target == 0 ? "A" : "B");
    cJSON_AddNumberToObject(response, "bytes_received", static_cast<double>(bytes_received));
    cJSON_AddNumberToObject(response, "bytes_written", static_cast<double>(written));
    cJSON_AddNumberToObject(response, "preflight_ms", static_cast<double>(preflight_ms));
    cJSON_AddNumberToObject(response, "receive_write_ms", static_cast<double>(receive_write_ms));
    cJSON_AddNumberToObject(response, "validation_ms", static_cast<double>(validation_ms));
    SendJson(req, response);
    vTaskDelay(pdMS_TO_TICKS(900)); esp_restart(); return ESP_OK;
}


constexpr uint32_t kOtaDiagnosticMagic = 0x3141544FU; // "OTA1"
constexpr uint16_t kOtaDiagnosticSchema = 1;
std::mutex ota_diagnostics_mutex;

struct OtaDiagnosticRecord {
    uint32_t magic = kOtaDiagnosticMagic;
    uint16_t schema = kOtaDiagnosticSchema;
    char status[24]{};
    char stage[24]{};
    char filename[64]{};
    char expected_version[24]{};
    char image_version[24]{};
    char project_name[32]{};
    char target_partition[8]{};
    uint32_t target_address = 0;
    uint32_t target_size = 0;
    uint32_t image_size = 0;
    uint32_t bytes_written = 0;
    uint32_t reset_reason_at_upload = 0;
    char error[96]{};
};

void SetOtaDiagnosticText(char* destination, size_t capacity, const char* value) {
    if (destination == nullptr || capacity == 0) return;
    std::snprintf(destination, capacity, "%s", value != nullptr ? value : "");
}

esp_err_t StoreOtaDiagnosticRecord(const OtaDiagnosticRecord& record) {
    std::lock_guard<std::mutex> lock(ota_diagnostics_mutex);
    nvs_handle_t handle = 0;
    esp_err_t result = nvs_open("ota_diag", NVS_READWRITE, &handle);
    if (result != ESP_OK) return result;
    result = nvs_set_blob(handle, "record", &record, sizeof(record));
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    return result;
}

bool LoadOtaDiagnosticRecord(OtaDiagnosticRecord& record) {
    std::lock_guard<std::mutex> lock(ota_diagnostics_mutex);
    nvs_handle_t handle = 0;
    if (nvs_open("ota_diag", NVS_READONLY, &handle) != ESP_OK) return false;
    size_t length = sizeof(record);
    const esp_err_t result = nvs_get_blob(handle, "record", &record, &length);
    nvs_close(handle);
    return result == ESP_OK && length == sizeof(record) &&
           record.magic == kOtaDiagnosticMagic && record.schema == kOtaDiagnosticSchema;
}

void PersistOtaDiagnosticRecord(const OtaDiagnosticRecord& record) {
    const esp_err_t result = StoreOtaDiagnosticRecord(record);
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "OTA diagnostic record could not be persisted: %s", esp_err_to_name(result));
    }
}

void SetOtaDiagnosticFailure(OtaDiagnosticRecord& record, const char* stage,
                             const char* error, size_t bytes_written) {
    SetOtaDiagnosticText(record.status, sizeof(record.status), "upload_failed");
    SetOtaDiagnosticText(record.stage, sizeof(record.stage), stage);
    SetOtaDiagnosticText(record.error, sizeof(record.error), error);
    record.bytes_written = static_cast<uint32_t>(bytes_written);
    PersistOtaDiagnosticRecord(record);
}

std::string ExtractOtaFilenameVersion(const char* filename) {
    const std::string name = filename != nullptr ? filename : "";
    constexpr char prefix[] = "chatai-tpios-";
    constexpr char suffix[] = ".bin";
    if (name.rfind(prefix, 0) != 0 || name.size() <= sizeof(prefix) - 1 + sizeof(suffix) - 1 ||
        name.compare(name.size() - (sizeof(suffix) - 1), sizeof(suffix) - 1, suffix) != 0) {
        return {};
    }
    const std::string version = name.substr(sizeof(prefix) - 1,
        name.size() - (sizeof(prefix) - 1) - (sizeof(suffix) - 1));
    if (version.empty() || !std::all_of(version.begin(), version.end(),
        [](unsigned char c) { return std::isdigit(c) != 0; })) return {};
    return version;
}

const esp_partition_t* FindOtaPartitionByLabel(const char* label) {
    if (label == nullptr) return nullptr;
    if (std::strcmp(label, "ota_0") == 0) {
        return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, "ota_0");
    }
    if (std::strcmp(label, "ota_1") == 0) {
        return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, "ota_1");
    }
    return nullptr;
}

const char* OtaImageStateName(esp_ota_img_states_t state) {
    switch (state) {
        case ESP_OTA_IMG_NEW: return "new";
        case ESP_OTA_IMG_PENDING_VERIFY: return "pending_verify";
        case ESP_OTA_IMG_VALID: return "valid";
        case ESP_OTA_IMG_INVALID: return "invalid";
        case ESP_OTA_IMG_ABORTED: return "aborted";
        default: return "unknown";
    }
}

esp_err_t OtaDiagnosticsGetHandler(httpd_req_t* req) {
    OtaDiagnosticRecord record{};
    const bool record_found = LoadOtaDiagnosticRecord(record);
    const esp_partition_t* running = esp_ota_get_running_partition();
    const esp_partition_t* boot = esp_ota_get_boot_partition();
    const esp_partition_t* target = record_found ? FindOtaPartitionByLabel(record.target_partition) : nullptr;
    esp_ota_img_states_t target_state{};
    const bool target_state_available = target != nullptr &&
        esp_ota_get_state_partition(target, &target_state) == ESP_OK;

    const char* effective_status = record_found ? record.status : "no_record";
    if (record_found && target != nullptr && running != nullptr) {
        if (target_state_available && target_state == ESP_OTA_IMG_ABORTED && running != target) {
            effective_status = "rolled_back";
        } else if (running == target) {
            if (target_state_available && target_state == ESP_OTA_IMG_PENDING_VERIFY) {
                effective_status = "booted_pending_verify";
            } else if (target_state_available && target_state == ESP_OTA_IMG_VALID) {
                effective_status = "booted_valid";
            } else {
                effective_status = "running_target_state_unknown";
            }
        } else if (std::strcmp(record.status, "uploading") == 0) {
            effective_status = target_state_available && target_state == ESP_OTA_IMG_INVALID
                ? "upload_interrupted_or_invalid" : "upload_not_selected_or_incomplete";
        } else if (std::strcmp(record.status, "boot_pending") == 0) {
            effective_status = "previous_firmware_running";
        }
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "record_found", record_found);
    cJSON_AddStringToObject(root, "effective_status", effective_status);
    if (record_found) {
        cJSON* saved = cJSON_AddObjectToObject(root, "record");
        cJSON_AddStringToObject(saved, "status", record.status);
        cJSON_AddStringToObject(saved, "stage", record.stage);
        cJSON_AddStringToObject(saved, "filename", record.filename);
        cJSON_AddStringToObject(saved, "expected_version", record.expected_version);
        cJSON_AddStringToObject(saved, "image_version", record.image_version);
        cJSON_AddStringToObject(saved, "project_name", record.project_name);
        cJSON_AddStringToObject(saved, "target_partition", record.target_partition);
        cJSON_AddNumberToObject(saved, "target_address", record.target_address);
        cJSON_AddNumberToObject(saved, "target_size", record.target_size);
        cJSON_AddNumberToObject(saved, "image_size", record.image_size);
        cJSON_AddNumberToObject(saved, "bytes_written", record.bytes_written);
        cJSON_AddNumberToObject(saved, "reset_reason_at_upload", record.reset_reason_at_upload);
        cJSON_AddStringToObject(saved, "error", record.error);
    }
    cJSON_AddBoolToObject(root, "target_partition_found", target != nullptr);
    cJSON_AddBoolToObject(root, "target_state_available", target_state_available);
    cJSON_AddStringToObject(root, "target_ota_state",
        target_state_available ? OtaImageStateName(target_state) : "unavailable");
    cJSON_AddStringToObject(root, "running_partition", running != nullptr ? running->label : "unknown");
    cJSON_AddStringToObject(root, "boot_partition", boot != nullptr ? boot->label : "unknown");
    cJSON_AddNumberToObject(root, "reset_reason", static_cast<int>(esp_reset_reason()));

    if (running != nullptr) {
        esp_app_desc_t running_desc{};
        if (esp_ota_get_partition_description(running, &running_desc) == ESP_OK) {
            cJSON_AddStringToObject(root, "running_version", running_desc.version);
            cJSON_AddStringToObject(root, "running_project", running_desc.project_name);
        } else {
            cJSON_AddStringToObject(root, "running_version", "unavailable");
            cJSON_AddStringToObject(root, "running_project", "unavailable");
        }
    } else {
        cJSON_AddStringToObject(root, "running_version", "unavailable");
        cJSON_AddStringToObject(root, "running_project", "unavailable");
    }
    SendJson(req, root);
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

    OtaDiagnosticRecord diagnostic{};
    SetOtaDiagnosticText(diagnostic.status, sizeof(diagnostic.status), "uploading");
    SetOtaDiagnosticText(diagnostic.stage, sizeof(diagnostic.stage), "begin");
    SetOtaDiagnosticText(diagnostic.filename, sizeof(diagnostic.filename), filename);
    const std::string expected_version = ExtractOtaFilenameVersion(filename);
    SetOtaDiagnosticText(diagnostic.expected_version, sizeof(diagnostic.expected_version), expected_version.c_str());
    SetOtaDiagnosticText(diagnostic.target_partition, sizeof(diagnostic.target_partition), target->label);
    diagnostic.target_address = target->address;
    diagnostic.target_size = target->size;
    diagnostic.image_size = static_cast<uint32_t>(image_size);
    diagnostic.reset_reason_at_upload = static_cast<uint32_t>(esp_reset_reason());
    diagnostic.bytes_written = 0;
    PersistOtaDiagnosticRecord(diagnostic);

    esp_ota_handle_t ota_handle = 0;
    esp_err_t result = esp_ota_begin(target, image_size, &ota_handle);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(result));
        SetOtaDiagnosticFailure(diagnostic, "begin", esp_err_to_name(result), 0);
        SendError(req, "500 Internal Server Error", "Không thể bắt đầu ghi firmware");
        return ESP_OK;
    }

    constexpr size_t kOtaReceiveBufferSize = 1024;
    std::unique_ptr<uint8_t, decltype(&std::free)> buffer(
        static_cast<uint8_t*>(std::malloc(kOtaReceiveBufferSize)), &std::free);
    if (!buffer) {
        esp_ota_abort(ota_handle);
        SetOtaDiagnosticFailure(diagnostic, "receive_buffer", "out_of_memory", 0);
        SendError(req, "500 Internal Server Error", "Không đủ bộ nhớ để nhận firmware");
        return ESP_OK;
    }
    size_t remaining = image_size;
    size_t written = 0;
    while (remaining > 0) {
        const size_t wanted = std::min(remaining, kOtaReceiveBufferSize);
        const int received = httpd_req_recv(req, reinterpret_cast<char*>(buffer.get()), wanted);
        if (received <= 0) {
            esp_ota_abort(ota_handle);
            ESP_LOGE(TAG, "OTA interrupted after %u bytes", static_cast<unsigned>(written));
            SetOtaDiagnosticFailure(diagnostic, "receive", "httpd_req_recv_failed", written);
            SendError(req, "400 Bad Request", "Tải firmware bị gián đoạn; firmware cũ vẫn được giữ");
            return ESP_OK;
        }
        result = esp_ota_write(ota_handle, buffer.get(), static_cast<size_t>(received));
        if (result != ESP_OK) {
            esp_ota_abort(ota_handle);
            ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(result));
            SetOtaDiagnosticFailure(diagnostic, "write", esp_err_to_name(result), written);
            SendError(req, "500 Internal Server Error", "Không thể ghi firmware vào phân vùng OTA");
            return ESP_OK;
        }
        remaining -= static_cast<size_t>(received);
        written += static_cast<size_t>(received);
    }

    result = esp_ota_end(ota_handle);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "OTA image validation failed: %s", esp_err_to_name(result));
        SetOtaDiagnosticFailure(diagnostic, "image_validation", esp_err_to_name(result), written);
        SendError(req, "400 Bad Request", "BIN không phải ESP-IDF application image hợp lệ");
        return ESP_OK;
    }

    esp_app_desc_t image_desc{};
    result = esp_ota_get_partition_description(target, &image_desc);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "OTA app descriptor read failed: %s", esp_err_to_name(result));
        SetOtaDiagnosticFailure(diagnostic, "descriptor_read", esp_err_to_name(result), written);
        SendError(req, "400 Bad Request", "Không đọc được descriptor của firmware vừa ghi");
        return ESP_OK;
    }
    SetOtaDiagnosticText(diagnostic.image_version, sizeof(diagnostic.image_version), image_desc.version);
    SetOtaDiagnosticText(diagnostic.project_name, sizeof(diagnostic.project_name), image_desc.project_name);
    diagnostic.bytes_written = static_cast<uint32_t>(written);
    if (!expected_version.empty() && expected_version != diagnostic.image_version) {
        const std::string mismatch = std::string("BIN descriptor version ") + diagnostic.image_version +
            " does not match filename version " + expected_version;
        SetOtaDiagnosticText(diagnostic.status, sizeof(diagnostic.status), "version_mismatch");
        SetOtaDiagnosticText(diagnostic.stage, sizeof(diagnostic.stage), "descriptor_check");
        SetOtaDiagnosticText(diagnostic.error, sizeof(diagnostic.error), mismatch.c_str());
        PersistOtaDiagnosticRecord(diagnostic);
        SendError(req, "400 Bad Request", "Phiên bản bên trong BIN không khớp phiên bản trên tên file; firmware mới chưa được chọn khởi động");
        return ESP_OK;
    }

    result = esp_ota_set_boot_partition(target);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(result));
        SetOtaDiagnosticFailure(diagnostic, "boot_partition_select", esp_err_to_name(result), written);
        SendError(req, "500 Internal Server Error", "Không thể chọn firmware mới để khởi động");
        return ESP_OK;
    }

    SetOtaDiagnosticText(diagnostic.status, sizeof(diagnostic.status), "boot_pending");
    SetOtaDiagnosticText(diagnostic.stage, sizeof(diagnostic.stage), "boot_partition_selected");
    diagnostic.bytes_written = static_cast<uint32_t>(written);
    PersistOtaDiagnosticRecord(diagnostic);
    ESP_LOGI(TAG, "OTA accepted %s: %u bytes -> %s (descriptor=%s project=%s)", filename,
             static_cast<unsigned>(written), target->label, diagnostic.image_version, diagnostic.project_name);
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
    const bool valid =
        (!key || (cJSON_IsString(key) && std::string(key->valuestring).size() <= 256)) &&
        (!clear_key || cJSON_IsBool(clear_key)) &&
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
    std::string previous_main_prompt;
    {
        Settings existing("gemini", false);
        existing_key = existing.GetString("api_key");
        const std::string legacy_prompt = existing.GetString("system_prompt",
            "Bạn là trợ lý ChatAI TPIOS. Hãy giao tiếp tự nhiên, thân thiện và rõ ràng bằng tiếng Việt. Chỉ trả lời bằng giọng nói trong phiên hội thoại thời gian thực.");
        const PromptProfileDefinition* main_definition = FindPromptProfile("main");
        previous_main_prompt = ReadPromptFromSettings(existing, main_definition, legacy_prompt);
        const std::string active_profile = existing.GetString("active_prompt", "main");
        const PromptProfileDefinition* active_definition = FindPromptProfile(active_profile);
        const std::string active_fallback = active_definition
            ? (std::strcmp(active_definition->id, "main") == 0 ? legacy_prompt : active_definition->default_text)
            : legacy_prompt;
        existing_prompt = active_definition
            ? ReadPromptFromSettings(existing, active_definition, active_fallback)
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

    const std::string expected_key = clear_api_key ? "" :
        (submitted_key.empty() ? existing_key : submitted_key);
    if (cJSON_IsTrue(enabled) && expected_key.empty()) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Enter an API key before enabling Gemini Live");
        return ESP_OK;
    }

    std::unique_lock<std::mutex> prompt_operation_lock;
    if (existing_prompt != prompt->valuestring) {
        prompt_operation_lock = std::unique_lock<std::mutex>(ota_mutex, std::try_to_lock);
        if (!prompt_operation_lock.owns_lock() || IsGeminiTransportBusy() || IsXiaozhiAudioBusy()) {
            cJSON_Delete(root);
            SendError(req, "409 Conflict", "Không ghi Prompt khi XiaoZhi/Gemini đang hội thoại, OTA hoặc Bluetooth scan đang chạy. Hãy chờ thiết bị về trạng thái rảnh rồi thử lại.");
            return ESP_OK;
        }
        const esp_err_t prompt_result =
            PromptStore::Save("main", prompt->valuestring, previous_main_prompt, true);
        if (prompt_result != ESP_OK) {
            cJSON_Delete(root);
            if (prompt_result == ESP_ERR_INVALID_SIZE) {
                SendError(req, "413 Content Too Large", "Prompt vượt giới hạn 10.000 byte UTF-8.");
            } else if (prompt_result == ESP_ERR_NO_MEM) {
                SendError(req, "503 Service Unavailable", "Không đủ RAM nội bộ để ghi Prompt an toàn.");
            } else {
                SendError(req, "500 Internal Server Error", "Không lưu được Prompt vào Flash; dữ liệu Prompt cũ được giữ nếu giao dịch chưa hoàn tất.");
            }
            return ESP_OK;
        }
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
            // Prompt content is stored transactionally in the dedicated Flash region.
            // NVS keeps only the active profile pointer and legacy fallback values.
            settings.SetString("active_prompt", "main");
        }
        settings.SetBool("enabled", cJSON_IsTrue(enabled));
    }
    // Verify NVS configuration and read the selected Prompt from Flash first,
    // falling back to legacy NVS data only when no valid Flash profile exists.
    bool saved = false;
    {
        Settings verify("gemini", false);
        const std::string legacy_prompt = verify.GetString("system_prompt",
            "Bạn là trợ lý ChatAI TPIOS. Hãy giao tiếp tự nhiên, thân thiện và rõ ràng bằng tiếng Việt. Chỉ trả lời bằng giọng nói trong phiên hội thoại thời gian thực.");
        const std::string active_profile = verify.GetString("active_prompt", "main");
        const PromptProfileDefinition* active_definition = FindPromptProfile(active_profile);
        const std::string active_fallback = active_definition
            ? (std::strcmp(active_definition->id, "main") == 0 ? legacy_prompt : active_definition->default_text)
            : legacy_prompt;
        const std::string verified_prompt = active_definition
            ? ReadPromptFromSettings(verify, active_definition, active_fallback)
            : legacy_prompt;
        saved = verify.GetString("api_key") == expected_key &&
                verify.GetString("model") == model->valuestring &&
                verified_prompt == prompt->valuestring &&
                verify.GetBool("enabled", false) == cJSON_IsTrue(enabled);
    }
    const bool enabled_value = cJSON_IsTrue(enabled);
    cJSON_Delete(root);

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
    SendJson(req, response);
    return ESP_OK;
}

} // namespace

bool WebAdminServerIsOtaBusyForTavily() {
    return IsOtaBusy();
}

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
void WebAdminServer::AddGeminiChatAssistantText(const std::string& text, bool turn_complete) {
    std::lock_guard<std::mutex> lock(gemini_chat_mutex);
    if (!text.empty()) {
        if (gemini_chat_pending.empty())
            gemini_chat_pending_time_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
        if (gemini_chat_pending.size() < kMaxGeminiChatPendingBytes) {
            const size_t remaining = kMaxGeminiChatPendingBytes - gemini_chat_pending.size();
            gemini_chat_pending.append(text.data(), std::min(text.size(), remaining));
        }
    }
    if (turn_complete && !gemini_chat_pending.empty()) {
        PushGeminiChatEntryLocked("assistant", gemini_chat_pending);
        gemini_chat_pending.clear();
        gemini_chat_pending_time_ms = 0;
    }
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

    if (!assets_wifi_event_handler_registered.exchange(true)) {
        const esp_err_t wifi_handler_result = esp_event_handler_register(
            WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, AssetsWifiEventHandler, nullptr);
        if (wifi_handler_result != ESP_OK) {
            assets_wifi_event_handler_registered.store(false);
            ESP_LOGW(TAG, "Assets diagnostics could not register Wi-Fi disconnect reason handler: %s",
                     esp_err_to_name(wifi_handler_result));
        }
    }

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = IndexHandler, .user_ctx = nullptr},
        {.uri = "/api/status", .method = HTTP_GET, .handler = StatusHandler, .user_ctx = nullptr},
        {.uri = "/api/ota/diagnostics", .method = HTTP_GET, .handler = OtaDiagnosticsGetHandler, .user_ctx = nullptr},
        {.uri = "/api/wifi/scan", .method = HTTP_POST, .handler = WifiScanHandler, .user_ctx = nullptr},
        {.uri = "/api/wifi/config", .method = HTTP_POST, .handler = WifiConfigPostHandler, .user_ctx = nullptr},
        {.uri = "/api/bluetooth/status", .method = HTTP_GET, .handler = BluetoothStatusHandler, .user_ctx = nullptr},
        {.uri = "/api/bluetooth/devices", .method = HTTP_GET, .handler = BluetoothDevicesHandler, .user_ctx = nullptr},
        {.uri = "/api/bluetooth/scan/start", .method = HTTP_POST, .handler = BluetoothScanStartHandler, .user_ctx = nullptr},
        {.uri = "/api/bluetooth/scan/stop", .method = HTTP_POST, .handler = BluetoothScanStopHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/wake", .method = HTTP_POST, .handler = GeminiWakeHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/chat", .method = HTTP_GET, .handler = GeminiChatHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/chat", .method = HTTP_POST, .handler = GeminiChatHandler, .user_ctx = nullptr},
        {.uri = "/api/wake-word/config", .method = HTTP_GET, .handler = WakeWordConfigHandler, .user_ctx = nullptr},
        {.uri = "/api/wake-word/config", .method = HTTP_POST, .handler = WakeWordConfigHandler, .user_ctx = nullptr},
        {.uri = "/api/wake-word/sensitivity", .method = HTTP_GET, .handler = WakeWordSensitivityHandler, .user_ctx = nullptr},
        {.uri = "/api/wake-word/sensitivity", .method = HTTP_POST, .handler = WakeWordSensitivityHandler, .user_ctx = nullptr},
        {.uri = "/api/assets/diagnostics", .method = HTTP_GET, .handler = AssetsUploadDiagnosticsHandler, .user_ctx = nullptr},
        {.uri = "/api/assets", .method = HTTP_POST, .handler = AssetsUploadHandler, .user_ctx = nullptr},
        {.uri = "/api/memory", .method = HTTP_GET, .handler = MemoryHandler, .user_ctx = nullptr},
        {.uri = "/api/memory", .method = HTTP_POST, .handler = MemoryHandler, .user_ctx = nullptr},
        {.uri = "/api/audio", .method = HTTP_POST, .handler = AudioConfigPostHandler, .user_ctx = nullptr},
        {.uri = "/api/config", .method = HTTP_GET, .handler = ConfigGetHandler, .user_ctx = nullptr},
        {.uri = "/api/config", .method = HTTP_POST, .handler = ConfigPostHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/prompts", .method = HTTP_GET, .handler = PromptProfileGetHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/prompts", .method = HTTP_POST, .handler = PromptProfilePostHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/models", .method = HTTP_GET, .handler = GeminiModelsGetHandler, .user_ctx = nullptr},
        {.uri = "/api/tavily/config", .method = HTTP_GET, .handler = TavilyConfigGetHandler, .user_ctx = nullptr},
        {.uri = "/api/tavily/config", .method = HTTP_POST, .handler = TavilyConfigPostHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/models/refresh", .method = HTTP_POST, .handler = GeminiModelsRefreshHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/logs", .method = HTTP_GET, .handler = GeminiLogsGetHandler, .user_ctx = nullptr},
        {.uri = "/api/gemini/logs/clear", .method = HTTP_POST, .handler = GeminiLogsClearHandler, .user_ctx = nullptr},
        {.uri = "/api/restart", .method = HTTP_POST, .handler = RestartHandler, .user_ctx = nullptr},
        {.uri = "/api/ota", .method = HTTP_POST, .handler = OtaUploadHandler, .user_ctx = nullptr},
        {.uri = "/api/music", .method = HTTP_POST, .handler = MusicHandler, .user_ctx = nullptr},
    };
    constexpr size_t kRouteReserveSlots = 4;
    constexpr size_t kRouteCount = sizeof(routes) / sizeof(routes[0]);
    static_assert(kRouteCount + kRouteReserveSlots <= 0xFFFFU,
                  "Web Admin URI handler capacity exceeds ESP-IDF limit");

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_len = 1536;
    config.max_uri_handlers = static_cast<uint16_t>(kRouteCount + kRouteReserveSlots);
    config.stack_size = 8192;

    if (httpd_start(&server, &config) != ESP_OK) {
        server = nullptr;
        ESP_LOGE(TAG, "Could not start local Web Admin");
        return;
    }

    {
        std::lock_guard<std::mutex> router_lock(router_diagnostics_mutex);
        router_diagnostics.declared = kRouteCount;
        router_diagnostics.capacity = config.max_uri_handlers;
        router_diagnostics.registered = 0;
        router_diagnostics.failures = 0;
        router_diagnostics.registration_complete = false;
        router_diagnostics.last_failed_uri.clear();
        router_diagnostics.last_error = ESP_OK;
    }
    for (const auto& route : routes) {
        const esp_err_t register_result = httpd_register_uri_handler(server, &route);
        std::lock_guard<std::mutex> router_lock(router_diagnostics_mutex);
        if (register_result == ESP_OK) {
            ++router_diagnostics.registered;
        } else {
            ++router_diagnostics.failures;
            router_diagnostics.last_failed_uri = route.uri ? route.uri : "(null)";
            router_diagnostics.last_error = register_result;
            ESP_LOGE(TAG, "URI registration failed: %s method=%d error=%s (%d); continuing with remaining routes",
                     route.uri ? route.uri : "(null)", static_cast<int>(route.method),
                     esp_err_to_name(register_result), static_cast<int>(register_result));
        }
    }
    {
        std::lock_guard<std::mutex> router_lock(router_diagnostics_mutex);
        router_diagnostics.registration_complete = true;
        if (router_diagnostics.failures == 0 &&
            router_diagnostics.registered == router_diagnostics.declared) {
            ESP_LOGI(TAG, "Web Admin URI registration healthy: %u/%u handlers, capacity=%u",
                     static_cast<unsigned>(router_diagnostics.registered),
                     static_cast<unsigned>(router_diagnostics.declared),
                     static_cast<unsigned>(router_diagnostics.capacity));
        } else {
            ESP_LOGE(TAG, "Web Admin router DEGRADED: registered=%u declared=%u failures=%u last_uri=%s error=%s",
                     static_cast<unsigned>(router_diagnostics.registered),
                     static_cast<unsigned>(router_diagnostics.declared),
                     static_cast<unsigned>(router_diagnostics.failures),
                     router_diagnostics.last_failed_uri.c_str(),
                     esp_err_to_name(router_diagnostics.last_error));
        }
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
    httpd_stop(server);
    server = nullptr;
    ESP_LOGI(TAG, "Local Web Admin stopped");
}
