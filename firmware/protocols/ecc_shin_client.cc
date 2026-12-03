#include "ecc_shin_client.h"
#include "settings.h"
#include <esp_crt_bundle.h>
#include <esp_timer.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <utility>

namespace {
constexpr size_t kMaxRequestBytes = 8192;
constexpr size_t kMaxResponseBytes = 24 * 1024;
constexpr int kHttpTimeoutMs = 8000;
constexpr int kWebSearchTimeoutMs = 25000;
struct HttpResponseContext { std::string body; bool oversized = false; };

esp_err_t HttpEventHandler(esp_http_client_event_t* event) {
    if (!event) return ESP_FAIL;
    auto* context = static_cast<HttpResponseContext*>(event->user_data);
    if (event->event_id == HTTP_EVENT_ON_DATA && context && event->data && event->data_len > 0) {
        const size_t length = static_cast<size_t>(event->data_len);
        if (context->body.size() + length > kMaxResponseBytes) {
            context->oversized = true;
            return ESP_FAIL;
        }
        context->body.append(static_cast<const char*>(event->data), length);
    }
    return ESP_OK;
}
void Wipe(std::string& value) {
    std::fill(value.begin(), value.end(), '\0');
    value.clear();
}
bool ValidBaseUrl(const std::string& url) {
    if (url.rfind("https://", 0) != 0 || url.size() < 12 || url.size() > 200) return false;
    return std::none_of(url.begin(), url.end(), [](unsigned char ch) {
        return std::isspace(ch) || ch == '@' || ch == '?' || ch == '#';
    });
}
std::string UrlEncode(const std::string& value) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 3);
    for (unsigned char ch : value) {
        const bool safe = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                          (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
                          ch == '.' || ch == '~';
        if (safe) out.push_back(static_cast<char>(ch));
        else { out.push_back('%'); out.push_back(hex[ch >> 4]); out.push_back(hex[ch & 15]); }
    }
    return out;
}

cJSON* MakeError(const char* message, const char* code = "ecc_backend_error") {
    cJSON* result = cJSON_CreateObject();
    cJSON_AddStringToObject(result, "status", "error");
    cJSON_AddBoolToObject(result, "retryable", false);
    cJSON_AddStringToObject(result, "code", code);
    cJSON_AddStringToObject(result, "message", message);
    return result;
}
} // namespace

EccShinClient::~EccShinClient() { Reset(); }
void EccShinClient::Reset() {
    Wipe(access_token_);
    token_expires_at_us_ = 0;
    token_base_url_.clear();
    token_device_id_.clear();
}
bool EccShinClient::IsConfigured() const {
    Settings settings("ecc_shin", false);
    const std::string url = settings.GetString("backend_url");
    const std::string device_id = settings.GetString("device_id");
    std::string secret = settings.GetString("device_secret");
    const bool valid = ValidBaseUrl(url) && !device_id.empty() && secret.size() >= 32 && secret.size() <= 256;
    Wipe(secret);
    return valid;
}

bool EccShinClient::RequestJson(const std::string& url, esp_http_client_method_t method,
                                const std::string& body, const std::string& bearer,
                                int& status, std::string& response, std::string* failure_reason, int timeout_ms) {
    status = 0;
    response.clear();
    if (body.size() > kMaxRequestBytes) {
        if (failure_reason) *failure_reason = "request_too_large";
        return false;
    }
    HttpResponseContext context;
    esp_http_client_config_t config{};
    config.url = url.c_str();
    config.method = method;
    config.event_handler = HttpEventHandler;
    config.user_data = &context;
    config.timeout_ms = timeout_ms;
    config.buffer_size = 2048;
    config.disable_auto_redirect = true;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        if (failure_reason) *failure_reason = "http_client_init_failed";
        return false;
    }
    esp_err_t result = ESP_OK;
    if (!body.empty()) result = esp_http_client_set_header(client, "Content-Type", "application/json");
    if (result == ESP_OK && !bearer.empty()) {
        std::string authorization = "Bearer " + bearer;
        result = esp_http_client_set_header(client, "Authorization", authorization.c_str());
        Wipe(authorization);
    }
    if (result == ESP_OK && !body.empty())
        result = esp_http_client_set_post_field(client, body.data(), static_cast<int>(body.size()));
    if (result == ESP_OK) result = esp_http_client_perform(client);
    status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (result != ESP_OK || context.oversized) {
        if (failure_reason) *failure_reason = context.oversized
            ? "response_too_large"
            : std::string("http_transport_") + esp_err_to_name(result);
        return false;
    }
    response = std::move(context.body);
    return true;
}
bool EccShinClient::PostJson(const std::string& url, const std::string& body,
                             const std::string& bearer, int& status, std::string& response, int timeout_ms) {
    return RequestJson(url, HTTP_METHOD_POST, body, bearer, status, response, nullptr, timeout_ms);
}

bool EccShinClient::EnsureToken(const std::string& base_url, const std::string& device_id,
                                const std::string& secret) {
    const int64_t now = esp_timer_get_time();
    if (!access_token_.empty() && now < token_expires_at_us_ &&
        token_base_url_ == base_url && token_device_id_ == device_id) return true;
    Reset();
    cJSON* request = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "deviceId", device_id.c_str());
    cJSON* secret_item = cJSON_AddStringToObject(request, "secret", secret.c_str());
    char* encoded = cJSON_PrintUnformatted(request);
    if (secret_item && secret_item->valuestring)
        std::fill(secret_item->valuestring, secret_item->valuestring + std::strlen(secret_item->valuestring), '\0');
    cJSON_Delete(request);
    if (!encoded) return false;
    std::string body(encoded);
    cJSON_free(encoded);
    int status = 0;
    std::string response;
    const bool sent = PostJson(base_url + "/v1/auth/token", body, "", status, response);
    Wipe(body);
    if (!sent || status != 200) { Wipe(response); return false; }
    cJSON* root = cJSON_ParseWithLength(response.data(), response.size());
    const cJSON* token = root ? cJSON_GetObjectItemCaseSensitive(root, "accessToken") : nullptr;
    const cJSON* expires = root ? cJSON_GetObjectItemCaseSensitive(root, "expiresIn") : nullptr;
    if (!cJSON_IsString(token) || !token->valuestring || token->valuestring[0] == '\0') {
        if (root) cJSON_Delete(root);
        Wipe(response);
        return false;
    }
    access_token_ = token->valuestring;
    const int seconds = cJSON_IsNumber(expires) ? std::max(60, expires->valueint - 60) : 840;
    token_expires_at_us_ = esp_timer_get_time() + static_cast<int64_t>(seconds) * 1000000LL;
    token_base_url_ = base_url;
    token_device_id_ = device_id;
    std::fill(token->valuestring, token->valuestring + std::strlen(token->valuestring), '\0');
    cJSON_Delete(root);
    Wipe(response);
    return true;
}

bool EccShinClient::SessionRequest(esp_http_client_method_t method, const std::string& body,
                                   int& status, std::string& response, std::string* failure_reason) {
    Settings settings("ecc_shin", false);
    std::string base_url = settings.GetString("backend_url");
    std::string device_id = settings.GetString("device_id");
    std::string secret = settings.GetString("device_secret");
    while (!base_url.empty() && base_url.back() == '/') base_url.pop_back();
    if (!ValidBaseUrl(base_url) || device_id.empty() || secret.size() < 32 || secret.size() > 256) {
        Wipe(secret);
        if (failure_reason) *failure_reason = "device_config_invalid";
        return false;
    }
    const bool authenticated = EnsureToken(base_url, device_id, secret);
    Wipe(secret);
    if (!authenticated) {
        if (failure_reason) *failure_reason = "device_auth_failed";
        return false;
    }
    bool sent = RequestJson(base_url + "/v1/sessions/current?provider=gemini_live",
                             method, body, access_token_, status, response, failure_reason);
    // Match the one-time 401 token refresh used by tool requests. A cached JWT can
    // become invalid after backend secret rotation or deployment changes.
    if (sent && status == 401) {
        Reset();
        Settings retry_settings("ecc_shin", false);
        std::string retry_secret = retry_settings.GetString("device_secret");
        const bool refreshed = EnsureToken(base_url, device_id, retry_secret);
        Wipe(retry_secret);
        if (!refreshed) {
            if (failure_reason) *failure_reason = "device_auth_refresh_failed";
            Wipe(response);
            return false;
        }
        sent = RequestJson(base_url + "/v1/sessions/current?provider=gemini_live",
                           method, body, access_token_, status, response, failure_reason);
    }
    if (sent && status != 200 && failure_reason && failure_reason->empty())
        *failure_reason = "http_status_" + std::to_string(status);
    return sent;
}

bool EccShinClient::LoadSessionHandle(std::string& handle) {
    handle.clear();
    int status = 0;
    std::string response;
    if (!SessionRequest(HTTP_METHOD_GET, "", status, response) || status != 200) {
        Wipe(response);
        return false;
    }
    cJSON* root = cJSON_ParseWithLength(response.data(), response.size());
    const cJSON* session = root ? cJSON_GetObjectItemCaseSensitive(root, "session") : nullptr;
    const cJSON* value = cJSON_IsObject(session)
        ? cJSON_GetObjectItemCaseSensitive(session, "session_handle") : nullptr;
    if (cJSON_IsString(value) && value->valuestring && std::strlen(value->valuestring) <= 4096)
        handle = value->valuestring;
    if (cJSON_IsString(value) && value->valuestring)
        std::fill(value->valuestring, value->valuestring + std::strlen(value->valuestring), '\0');
    if (root) cJSON_Delete(root);
    Wipe(response);
    return true;
}
bool EccShinClient::SaveSessionHandle(const std::string& handle, std::string& failure_reason) {
    failure_reason.clear();
    if (handle.empty() || handle.size() > 4096) {
        failure_reason = "invalid_session_handle";
        return false;
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "provider", "gemini_live");
    cJSON_AddStringToObject(root, "sessionHandle", handle.c_str());
    char* encoded = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!encoded) {
        failure_reason = "request_encode_failed";
        return false;
    }
    std::string body(encoded);
    std::fill(encoded, encoded + std::strlen(encoded), '\0');
    cJSON_free(encoded);
    int status = 0;
    std::string response;
    const bool sent = SessionRequest(HTTP_METHOD_PUT, body, status, response, &failure_reason);
    bool ok = sent && status == 200;
    if (sent && !ok) {
        std::string backend_code;
        cJSON* error_root = cJSON_ParseWithLength(response.data(), response.size());
        const cJSON* error = error_root ? cJSON_GetObjectItemCaseSensitive(error_root, "error") : nullptr;
        const cJSON* code = cJSON_IsObject(error)
            ? cJSON_GetObjectItemCaseSensitive(error, "code") : nullptr;
        if (cJSON_IsString(code) && code->valuestring && std::strlen(code->valuestring) <= 64)
            backend_code = code->valuestring;
        if (error_root) cJSON_Delete(error_root);
        failure_reason = "http_status_" + std::to_string(status);
        if (!backend_code.empty()) failure_reason += "_backend_" + backend_code;
    }
    Wipe(body);
    Wipe(response);
    return ok;
}

bool EccShinClient::AuthenticatedRequest(const std::string& path, esp_http_client_method_t method,
                                         const std::string& body, int& status, std::string& response,
                                         std::string& failure_reason) {
    Settings settings("ecc_shin", false);
    std::string base_url = settings.GetString("backend_url");
    const std::string device_id = settings.GetString("device_id");
    std::string secret = settings.GetString("device_secret");
    while (!base_url.empty() && base_url.back() == '/') base_url.pop_back();
    if (!ValidBaseUrl(base_url) || device_id.empty() || secret.size() < 32 || secret.size() > 256) {
        Wipe(secret);
        failure_reason = "device_config_invalid";
        return false;
    }
    bool authenticated = EnsureToken(base_url, device_id, secret);
    Wipe(secret);
    if (!authenticated) { failure_reason = "device_auth_failed"; return false; }
    bool sent = RequestJson(base_url + path, method, body, access_token_, status, response, &failure_reason);
    if (sent && status == 401) {
        Reset();
        Settings retry("ecc_shin", false);
        std::string retry_secret = retry.GetString("device_secret");
        const bool refreshed = EnsureToken(base_url, device_id, retry_secret);
        Wipe(retry_secret);
        if (!refreshed) { failure_reason = "device_auth_refresh_failed"; Wipe(response); return false; }
        sent = RequestJson(base_url + path, method, body, access_token_, status, response, &failure_reason);
    }
    if (!sent) return false;
    if (status != 200) { failure_reason = "http_status_" + std::to_string(status); Wipe(response); return false; }
    failure_reason.clear();
    return true;
}

bool EccShinClient::ListMemoryEntries(const std::string& type, const std::string& query, int offset,
                                      std::string& response, std::string& failure_reason) {
    if ((!type.empty() && type != "session" && type != "long_term" &&
         type != "user_preferences" && type != "project_knowledge") ||
        query.size() > 480 || offset < 0 || offset > 100) {
        failure_reason = "invalid_memory_query";
        return false;
    }
    std::string path = "/v1/memory?limit=10&offset=" + std::to_string(offset);
    if (!type.empty()) path += "&type=" + UrlEncode(type);
    if (!query.empty()) path += "&q=" + UrlEncode(query);
    int status = 0;
    return AuthenticatedRequest(path, HTTP_METHOD_GET, "", status, response, failure_reason);
}

bool EccShinClient::DeleteMemoryEntry(const std::string& id, std::string& failure_reason) {
    if (id.size() != 64 || !std::all_of(id.begin(), id.end(), [](unsigned char ch) {
            return std::isxdigit(ch) != 0;
        })) {
        failure_reason = "invalid_memory_id";
        return false;
    }
    int status = 0;
    std::string response;
    const bool ok = AuthenticatedRequest("/v1/memory/" + id, HTTP_METHOD_DELETE, "",
                                         status, response, failure_reason);
    Wipe(response);
    return ok;
}

bool EccShinClient::ClearSessionHandle() {
    int status = 0;
    std::string response;
    const bool ok = SessionRequest(HTTP_METHOD_DELETE, "", status, response) && status == 200;
    Wipe(response);
    return ok;
}

cJSON* EccShinClient::ExecuteTool(const std::string& tool, const cJSON* input) {
    if (tool != "web_search" && tool != "gold_price" && tool != "fuel_price" && tool != "memory_read" && tool != "memory_save")
        return MakeError("This ECC Shin tool is not supported.", "unsupported_tool");
    Settings settings("ecc_shin", false);
    std::string base_url = settings.GetString("backend_url");
    std::string device_id = settings.GetString("device_id");
    std::string secret = settings.GetString("device_secret");
    while (!base_url.empty() && base_url.back() == '/') base_url.pop_back();
    if (!ValidBaseUrl(base_url) || device_id.empty() || secret.size() < 32 || secret.size() > 256) {
        Wipe(secret);
        return MakeError("ECC Shin is not configured. Add the backend URL, device ID and device secret in Web Admin.", "not_configured");
    }
    if (!EnsureToken(base_url, device_id, secret)) {
        Wipe(secret);
        return MakeError("Device authentication failed or the ECC Shin backend is unavailable. Check the device credentials and backend status.", "device_auth_failed");
    }
    Wipe(secret);
    cJSON* request = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "tool", tool.c_str());
    cJSON_AddItemToObject(request, "input",
        input && cJSON_IsObject(input) ? cJSON_Duplicate(input, true) : cJSON_CreateObject());
    char* encoded = cJSON_PrintUnformatted(request);
    cJSON_Delete(request);
    if (!encoded) return MakeError("Could not encode the ECC Shin request.");
    std::string body(encoded);
    cJSON_free(encoded);
    int status = 0;
    std::string response;
    const int tool_timeout_ms = tool == "web_search" ? kWebSearchTimeoutMs : kHttpTimeoutMs;
    bool sent = PostJson(base_url + "/v1/tools/execute", body, access_token_, status, response, tool_timeout_ms);
    Wipe(body);
    if (sent && status == 401) {
        Reset();
        Settings retry_settings("ecc_shin", false);
        std::string retry_secret = retry_settings.GetString("device_secret");
        const bool refreshed = EnsureToken(base_url, device_id, retry_secret);
        Wipe(retry_secret);
        if (refreshed) {
            cJSON* retry_request = cJSON_CreateObject();
            cJSON_AddStringToObject(retry_request, "tool", tool.c_str());
            cJSON_AddItemToObject(retry_request, "input",
                input && cJSON_IsObject(input) ? cJSON_Duplicate(input, true) : cJSON_CreateObject());
            char* retry_encoded = cJSON_PrintUnformatted(retry_request);
            cJSON_Delete(retry_request);
            if (retry_encoded) {
                std::string retry_body(retry_encoded);
                cJSON_free(retry_encoded);
                sent = PostJson(base_url + "/v1/tools/execute", retry_body, access_token_, status, response, tool_timeout_ms);
                Wipe(retry_body);
            } else sent = false;
        } else sent = false;
    }
    if (!sent) { Wipe(response); return MakeError("ECC Shin backend request failed or timed out. Check Wi-Fi and backend availability.", "backend_unavailable"); }
    cJSON* root = cJSON_ParseWithLength(response.data(), response.size());
    Wipe(response);
    if (status == 200 && cJSON_IsObject(root) &&
        cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "ok"))) {
        cJSON* result = cJSON_CreateObject();
        cJSON_AddStringToObject(result, "status", "ok");
        cJSON_AddBoolToObject(result, "retryable", false);
        const cJSON* data = cJSON_GetObjectItemCaseSensitive(root, "data");
        cJSON_AddItemToObject(result, "data", data ? cJSON_Duplicate(data, true) : cJSON_CreateObject());
        const cJSON* fetched_at = cJSON_GetObjectItemCaseSensitive(root, "fetchedAt");
        if (cJSON_IsString(fetched_at)) cJSON_AddStringToObject(result, "fetchedAt", fetched_at->valuestring);
        const cJSON* request_id = cJSON_GetObjectItemCaseSensitive(root, "requestId");
        if (cJSON_IsString(request_id)) cJSON_AddStringToObject(result, "requestId", request_id->valuestring);
        cJSON_Delete(root);
        return result;
    }
    std::string message = status == 401
        ? "Device authentication was rejected. Verify the device ID and secret."
        : "ECC Shin could not complete this tool request.";
    std::string code = status == 401 ? "invalid_device_token" : "tool_execution_failed";
    if (cJSON_IsObject(root)) {
        const cJSON* error = cJSON_GetObjectItemCaseSensitive(root, "error");
        const cJSON* server_message = cJSON_IsObject(error) ? cJSON_GetObjectItemCaseSensitive(error, "message") : nullptr;
        const cJSON* server_code = cJSON_IsObject(error) ? cJSON_GetObjectItemCaseSensitive(error, "code") : nullptr;
        if (cJSON_IsString(server_message) && server_message->valuestring) message = server_message->valuestring;
        if (cJSON_IsString(server_code) && server_code->valuestring) code = server_code->valuestring;
    }
    if (root) cJSON_Delete(root);
    return MakeError(message.c_str(), code.c_str());
}
