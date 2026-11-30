#include "web_admin_server.h"

#include "settings.h"
#include <esp_http_server.h>
#include <mdns.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_log.h>
#include <wifi_manager.h>
#include <cJSON.h>
#include <algorithm>
#include <mutex>
#include <string>
#include <cstring>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

extern const char web_admin_html_start[] asm("_binary_web_admin_html_start");
extern const char web_admin_html_end[] asm("_binary_web_admin_html_end");

#ifndef CHATAI_FIRMWARE_VERSION
#define CHATAI_FIRMWARE_VERSION "0"
#endif

namespace {
constexpr char TAG[] = "WebAdmin";
constexpr size_t kMaxBody = 4096;
std::mutex ota_mutex;
httpd_handle_t server = nullptr;
std::mutex server_mutex;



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
    cJSON_AddStringToObject(root, "ip", wifi.GetIpAddress().c_str());
    cJSON_AddStringToObject(root, "ssid", wifi.GetSsid().c_str());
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
    SendJson(req, root);
    return ESP_OK;
}

esp_err_t ConfigGetHandler(httpd_req_t* req) {
    Settings settings("gemini", false);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "model", settings.GetString("model", "gemini-3.8-live").c_str());
    cJSON_AddStringToObject(root, "system_prompt", settings.GetString(
        "system_prompt",
        "You are ChatAI TPIOS, a helpful Vietnamese voice assistant. Speak naturally in Vietnamese unless the user asks for another language. Keep replies concise and conversational."
    ).c_str());
    cJSON_AddBoolToObject(root, "enabled", settings.GetBool("enabled", false));
    SendJson(req, root);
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
    if (req->content_len == 0 || req->content_len > kMaxBody) {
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

    const bool valid =
        (!key || (cJSON_IsString(key) && std::string(key->valuestring).size() <= 256)) &&
        cJSON_IsString(model) && std::strlen(model->valuestring) > 0 &&
        std::strlen(model->valuestring) <= 96 &&
        cJSON_IsString(prompt) && std::strlen(prompt->valuestring) <= 1024 &&
        cJSON_IsBool(enabled);
    if (!valid) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Invalid model, prompt, key or enabled value");
        return ESP_OK;
    }

    Settings existing("gemini", false);
    const bool has_key = !existing.GetString("api_key").empty() ||
                         (key && key->valuestring && key->valuestring[0] != '\0');
    if (cJSON_IsTrue(enabled) && !has_key) {
        cJSON_Delete(root);
        SendError(req, "400 Bad Request", "Enter an API key before enabling Gemini Live");
        return ESP_OK;
    }

    {
        Settings settings("gemini", true);
        if (key && key->valuestring && key->valuestring[0] != '\0') {
            settings.SetString("api_key", key->valuestring);
        }
        settings.SetString("model", model->valuestring);
        settings.SetString("system_prompt", prompt->valuestring);
        settings.SetBool("enabled", cJSON_IsTrue(enabled));
    }
    cJSON_Delete(root);

    cJSON* response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "message", "Đã lưu. Khởi động lại thiết bị để áp dụng cấu hình Gemini.");
    SendJson(req, response);
    return ESP_OK;
}

} // namespace

void WebAdminServer::Start() {
    std::lock_guard<std::mutex> lock(server_mutex);
    if (server) return;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_handlers = 5;
    config.stack_size = 8192;

    if (httpd_start(&server, &config) != ESP_OK) {
        server = nullptr;
        ESP_LOGE(TAG, "Could not start local Web Admin");
        return;
    }

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = IndexHandler, .user_ctx = nullptr},
        {.uri = "/api/status", .method = HTTP_GET, .handler = StatusHandler, .user_ctx = nullptr},
        {.uri = "/api/config", .method = HTTP_GET, .handler = ConfigGetHandler, .user_ctx = nullptr},
        {.uri = "/api/config", .method = HTTP_POST, .handler = ConfigPostHandler, .user_ctx = nullptr},
        {.uri = "/api/ota", .method = HTTP_POST, .handler = OtaUploadHandler, .user_ctx = nullptr},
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
    httpd_stop(server);
    server = nullptr;
    ESP_LOGI(TAG, "Local Web Admin stopped");
}
