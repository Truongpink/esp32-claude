#include "network_manager.h"
#include "web_admin.h"
#include "display_manager.h"
#include "diagnostic_manager.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <initializer_list>
#include <cstdio>
#include <cstring>
#include <string>
#include <mutex>
#include <utility>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/inet.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <sys/time.h>

#include <esp_event.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <lwip/ip4_addr.h>
#include <nvs.h>

namespace {
constexpr char kTag[] = "ChatAI-WiFi";
constexpr char kNvsNamespace[] = "chatai_net";
constexpr char kSsidKey[] = "ssid";
constexpr char kPasswordKey[] = "password";
constexpr char kFirmwareBuildKey[] = "fw_build";

constexpr size_t kMaxFormLength = 512;
constexpr uint32_t kStaStableConnectionMs = 60000;
constexpr uint32_t kApStartRetryMs = 5000;

esp_netif_t* g_sta_netif = nullptr;
esp_netif_t* g_ap_netif = nullptr;
httpd_handle_t g_http_server = nullptr;
esp_event_handler_instance_t g_wifi_handler{};
esp_event_handler_instance_t g_ip_handler{};
bool g_initialized = false;
std::atomic<bool> g_has_credentials{false};
std::atomic<uint8_t> g_reconnect_attempts{0};
std::atomic<TickType_t> g_next_reconnect_ticks{0};
std::atomic<TickType_t> g_sta_outage_started_ticks{0};
std::atomic<TickType_t> g_sta_connected_since_ticks{0};
std::atomic<TickType_t> g_next_ap_retry_ticks{0};
std::atomic<bool> g_connected{false};
std::mutex g_connection_callback_mutex;
chatai::network::NetworkManager::ConnectionCallback g_connection_callback;
std::atomic<bool> g_internet_available{false};
std::atomic<bool> g_provisioning_started{false};
std::mutex g_provisioning_mutex;
std::string g_provisioning_ssid;
std::string g_form_token;
bool g_dns_started = false;
std::atomic<int> g_last_ip_state{-1};
std::atomic<int> g_last_dns_state{-1};
std::atomic<int> g_last_tcp_state{-1};
std::atomic<int> g_wifi_setup_state{0};
std::atomic<int> g_wifi_disconnect_reason{0};
std::atomic<bool> g_connection_pending{false};
// Distinguish the disconnect requested while replacing Wi-Fi credentials
// from a failure of the new connection attempt.
std::atomic<bool> g_expected_reconfigure_disconnect{false};
std::mutex g_pending_credentials_mutex;
std::string g_pending_ssid;
std::string g_pending_password;

void NotifyConnectionState(bool connected) {
    chatai::network::NetworkManager::ConnectionCallback callback;
    {
        std::lock_guard<std::mutex> lock(g_connection_callback_mutex);
        callback = g_connection_callback;
    }
    if (callback) {
        callback(connected, connected ? chatai::network::NetworkManager::GetSsid() : std::string{});
    }
}

esp_err_t SaveCredentials(const std::string& ssid, const std::string& password);
void SavePendingCredentials();
esp_err_t StartProvisioning();
esp_err_t StopProvisioning();

void MarkStaOutageStarted() {
    if (!g_has_credentials.load() || g_connection_pending.load()) return;
    TickType_t now = xTaskGetTickCount();
    if (now == 0) now = 1;
    TickType_t expected = 0;
    if (g_sta_outage_started_ticks.compare_exchange_strong(expected, now)) {
        chatai::diagnostics::Add("WIFI_RECOVERY", "OUTAGE_START",
                                 "STA lost connectivity; stability timer started");
    }
}

void WifiReconnectTask(void*) {
    while (true) {
        const TickType_t now = xTaskGetTickCount();
        if (g_connected.load()) {
            const TickType_t connected_since = g_sta_connected_since_ticks.load();
            if (connected_since != 0 &&
                now - connected_since >= pdMS_TO_TICKS(kStaStableConnectionMs)) {
                if (g_sta_outage_started_ticks.exchange(0) != 0) {
                    chatai::diagnostics::Add("WIFI_RECOVERY", "STA_STABLE",
                                             "STA remained connected for 60000 ms");
                }
                g_reconnect_attempts.store(0);
                g_next_reconnect_ticks.store(0);
                g_next_ap_retry_ticks.store(0);
                // Keep SoftAP available permanently as an independent
                // Web Admin and OTA path. STA stability must not disable it.
                if (g_provisioning_started.load()) {
                    chatai::diagnostics::Add(
                        "WIFI_RECOVERY", "AP_PERSISTENT",
                        "STA is stable; management SoftAP remains enabled");
                }
            }
        } else if (g_connection_pending.load() && g_initialized) {
            const TickType_t due = g_next_reconnect_ticks.load();
            if (due != 0 && static_cast<int32_t>(now - due) >= 0) {
                g_next_reconnect_ticks.store(0);
                const esp_err_t result = esp_wifi_connect();
                if (result != ESP_OK && g_connection_pending.exchange(false)) {
                    g_wifi_setup_state.store(4);
                    chatai::diagnostics::Add(
                        "WIFI", "RETRY_START_FAILED", esp_err_to_name(result));
                    chatai::display::Notify("WI-FI", "Thu ket noi lai that bai");
                    const esp_err_t ap_result = StartProvisioning();
                    if (ap_result != ESP_OK) {
                        ESP_LOGE(kTag, "Could not keep Wi-Fi setup AP after retry failure: %s",
                                 esp_err_to_name(ap_result));
                    }
                } else if (result == ESP_OK) {
                    chatai::diagnostics::Add(
                        "WIFI", "RETRY_STARTED",
                        "Second STA connection attempt started after 3000 ms");
                }
            }
        } else if (g_has_credentials.load() && !g_connection_pending.load() && g_initialized) {
            MarkStaOutageStarted();
            const TickType_t outage_started = g_sta_outage_started_ticks.load();
            if (outage_started != 0 &&
                now - outage_started >= pdMS_TO_TICKS(kStaStableConnectionMs) &&
                !g_provisioning_started.load()) {
                const TickType_t ap_retry_due = g_next_ap_retry_ticks.load();
                if (ap_retry_due == 0 || static_cast<int32_t>(now - ap_retry_due) >= 0) {
                    const esp_err_t ap_result = StartProvisioning();
                    if (ap_result == ESP_OK) {
                        g_next_ap_retry_ticks.store(0);
                        chatai::diagnostics::Add(
                            "WIFI_RECOVERY", "AP_FALLBACK_STARTED",
                            "STA was not stable for 60000 ms; setup AP enabled");
                    } else {
                        g_next_ap_retry_ticks.store(now + pdMS_TO_TICKS(kApStartRetryMs));
                        char detail[96]{};
                        std::snprintf(detail, sizeof(detail), "error=%s retry_ms=%lu",
                                      esp_err_to_name(ap_result),
                                      static_cast<unsigned long>(kApStartRetryMs));
                        chatai::diagnostics::Add("WIFI_RECOVERY", "AP_FALLBACK_FAILED", detail);
                        ESP_LOGE(kTag, "Could not start fallback setup AP: %s",
                                 esp_err_to_name(ap_result));
                    }
                }
            }

            const TickType_t due = g_next_reconnect_ticks.load();
            if (due != 0 && static_cast<int32_t>(now - due) >= 0) {
                uint8_t attempt = g_reconnect_attempts.load();
                if (attempt < 255) ++attempt;
                g_reconnect_attempts.store(attempt);
                const uint32_t backoff_ms = std::min<uint32_t>(
                    1000u << std::min<unsigned>(attempt > 0 ? attempt - 1 : 0, 5), 30000u);
                const esp_err_t result = esp_wifi_connect();
                char detail[128]{};
                std::snprintf(detail, sizeof(detail),
                    "attempt=%u backoff_ms=%lu reason=%d result=%s",
                    static_cast<unsigned>(attempt), static_cast<unsigned long>(backoff_ms),
                    g_wifi_disconnect_reason.load(), esp_err_to_name(result));
                ESP_LOGW(kTag, "Saved Wi-Fi reconnect: %s", detail);
                chatai::diagnostics::Add("WIFI_RECONNECT",
                                         result == ESP_OK ? "ATTEMPT" : "FAIL", detail);
                g_next_reconnect_ticks.store(
                    result == ESP_OK ? 0 : now + pdMS_TO_TICKS(backoff_ms));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

bool ProbeXiaozhiServer() {
    if (g_sta_netif == nullptr) return false;

    esp_netif_ip_info_t ip_info{};
    if (esp_netif_get_ip_info(g_sta_netif, &ip_info) != ESP_OK ||
        ip_info.ip.addr == 0 || ip_info.gw.addr == 0) {
        if (g_last_ip_state.exchange(0) != 0)
            chatai::diagnostics::Add("NETWORK", "FAIL", "STA IP or gateway unavailable");
        return false;
    }
    if (g_last_ip_state.exchange(1) != 1) {
        char ip_text[16]{}, gateway_text[16]{}, network_detail[96]{};
        ip4addr_ntoa_r(reinterpret_cast<const ip4_addr_t*>(&ip_info.ip), ip_text, sizeof(ip_text));
        ip4addr_ntoa_r(reinterpret_cast<const ip4_addr_t*>(&ip_info.gw), gateway_text, sizeof(gateway_text));
        std::snprintf(network_detail, sizeof(network_detail), "IP=%s gateway=%s", ip_text, gateway_text);
        chatai::diagnostics::Add("NETWORK", "OK", network_detail);
    }

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    const int lookup_result = getaddrinfo(
        "api.tenclass.net", "443", &hints, &addresses);
    if (lookup_result != 0 || addresses == nullptr) {
        char detail[96]{};
        std::snprintf(detail, sizeof(detail), "getaddrinfo failed code=%d", lookup_result);
        if (g_last_dns_state.exchange(0) != 0)
            chatai::diagnostics::Add("DNS", "FAIL", detail);
        return false;
    }
    if (g_last_dns_state.exchange(1) != 1)
        chatai::diagnostics::Add("DNS", "OK", "api.tenclass.net resolved");

    bool reachable = false;
    for (addrinfo* address = addresses; address != nullptr && !reachable;
         address = address->ai_next) {
        const int socket_fd = socket(address->ai_family, address->ai_socktype,
                                     address->ai_protocol);
        if (socket_fd < 0) continue;

        const int flags = fcntl(socket_fd, F_GETFL, 0);
        if (flags < 0 || fcntl(socket_fd, F_SETFL, flags | O_NONBLOCK) < 0) {
            close(socket_fd);
            continue;
        }

        const int connect_result = connect(
            socket_fd, address->ai_addr, address->ai_addrlen);
        if (connect_result == 0) {
            reachable = true;
        } else if (errno == EINPROGRESS) {
            fd_set write_set;
            FD_ZERO(&write_set);
            FD_SET(socket_fd, &write_set);
            timeval timeout{};
            timeout.tv_sec = 4;
            const int selected = select(
                socket_fd + 1, nullptr, &write_set, nullptr, &timeout);
            if (selected > 0) {
                int socket_error = 0;
                socklen_t error_length = sizeof(socket_error);
                reachable = getsockopt(
                    socket_fd, SOL_SOCKET, SO_ERROR,
                    &socket_error, &error_length) == 0 && socket_error == 0;
            }
        }
        close(socket_fd);
    }

    freeaddrinfo(addresses);
    const int tcp_state = reachable ? 1 : 0;
    if (g_last_tcp_state.exchange(tcp_state) != tcp_state)
        chatai::diagnostics::Add("TCP_443", reachable ? "OK" : "FAIL",
                                 reachable ? "Xiaozhi endpoint reachable on port 443" :
                                             "TCP connection to Xiaozhi port 443 failed");
    return reachable;
}

void InternetCheckTask(void*) {
    while (true) {
        if (!g_connected.load()) {
            g_internet_available.store(false);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        // Persist router credentials as soon as STA has an IP. This is
        // deliberately independent of DNS/TCP reachability to any AI server.
        SavePendingCredentials();
        const bool available = ProbeXiaozhiServer();
        const bool previous = g_internet_available.exchange(available);
        if (available != previous) {
            if (available) {
                ESP_LOGI(kTag, "Internet verified: Xiaozhi DNS resolved and TCP port 443 reachable");
                chatai::diagnostics::Add("INTERNET", "OK", "DNS and TCP 443 probe passed");
            } else {
                ESP_LOGW(kTag, "Internet unavailable: Xiaozhi DNS or TCP port 443 check failed");
                chatai::diagnostics::Add("INTERNET", "FAIL", "DNS or TCP 443 probe failed");
            }
        }

        // Keep APSTA only while provisioning or waiting for a usable router
        // connection. Once the network is verified, return to the original
        // ChatAI STA-only operating mode.
        if (available && g_provisioning_started.load()) {
            const esp_err_t stop_result = StopProvisioning();
            if (stop_result != ESP_OK) {
                ESP_LOGW(kTag, "Could not stop setup AP after Wi-Fi verification: %s",
                         esp_err_to_name(stop_result));
            }
        }

        // Router connectivity is established by STA receiving IPv4. This
        // service probe must never change the router/Web Admin connection state.

        vTaskDelay(pdMS_TO_TICKS(available ? 10000 : 5000));
    }
}

bool ReadCredentials(const char* name_space, const char* ssid_key,
                     const char* password_key, std::string& ssid,
                     std::string& password) {
    nvs_handle_t handle;
    if (nvs_open(name_space, NVS_READONLY, &handle) != ESP_OK) return false;

    size_t ssid_size = 0;
    size_t password_size = 0;
    const esp_err_t ssid_result = nvs_get_str(handle, ssid_key, nullptr, &ssid_size);
    const esp_err_t password_result =
        nvs_get_str(handle, password_key, nullptr, &password_size);
    if (ssid_result != ESP_OK || password_result != ESP_OK ||
        ssid_size <= 1 || ssid_size > 33 || password_size == 0 || password_size > 65) {
        nvs_close(handle);
        return false;
    }

    ssid.resize(ssid_size);
    password.resize(password_size);
    const esp_err_t read_ssid = nvs_get_str(handle, ssid_key, ssid.data(), &ssid_size);
    const esp_err_t read_password =
        nvs_get_str(handle, password_key, password.data(), &password_size);
    nvs_close(handle);

    if (read_ssid == ESP_OK && read_password == ESP_OK) {
        ssid.resize(ssid_size - 1);
        password.resize(password_size - 1);
    }
    return read_ssid == ESP_OK && read_password == ESP_OK && !ssid.empty();
}

esp_err_t EraseCredentialNamespace(const char* name_space);

bool LoadCredentials(std::string& ssid, std::string& password) {
    // Preserve ChatAI credentials across firmware updates. Do not import
    // legacy credentials from the previous Xiaozhi namespace.
    EraseCredentialNamespace("wifi");
    return ReadCredentials(kNvsNamespace, kSsidKey, kPasswordKey, ssid, password);
}


esp_err_t EraseCredentialNamespace(const char* name_space) {
    nvs_handle_t handle;
    esp_err_t result = nvs_open(name_space, NVS_READWRITE, &handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (result != ESP_OK) return result;
    bool changed = false;
    for (unsigned index = 0; index <= 9; ++index) {
        const std::string suffix = index == 0 ? "" : std::to_string(index);
        const std::string ssid_key = "ssid" + suffix;
        const std::string password_key = "password" + suffix;
        for (const char* key : {ssid_key.c_str(), password_key.c_str()}) {
            result = nvs_erase_key(handle, key);
            if (result == ESP_OK) changed = true;
            else if (result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
            else {
                nvs_close(handle);
                return result;
            }
        }
    }
    if (std::strcmp(name_space, kNvsNamespace) == 0) {
        result = nvs_erase_key(handle, kFirmwareBuildKey);
        if (result == ESP_OK) changed = true;
        else if (result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
        else {
            nvs_close(handle);
            return result;
        }
    }
    if (changed) result = nvs_commit(handle);
    nvs_close(handle);
    return result;
}

esp_err_t SaveCredentials(const std::string& ssid, const std::string& password) {
    nvs_handle_t handle;
    esp_err_t result = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (result != ESP_OK) return result;
    result = nvs_set_str(handle, kSsidKey, ssid.c_str());
    if (result == ESP_OK) result = nvs_set_str(handle, kPasswordKey, password.c_str());
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    return result;
}

void SavePendingCredentials() {
    if (!g_connection_pending.load()) return;
    std::lock_guard<std::mutex> lock(g_pending_credentials_mutex);
    if (!g_connection_pending.load()) return;

    const esp_err_t result = SaveCredentials(g_pending_ssid, g_pending_password);
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "Could not save router Wi-Fi credentials: %s", esp_err_to_name(result));
        chatai::diagnostics::Add("WIFI", "CREDENTIAL_SAVE_FAILED", esp_err_to_name(result));
        chatai::display::Notify("WI-FI", "Loi luu cau hinh");
        return;
    }

    g_connection_pending.store(false);
    g_has_credentials.store(true);
    g_wifi_setup_state.store(3);
    chatai::diagnostics::Add("WIFI", "CREDENTIALS_SAVED",
                             "Router credentials committed after STA received IPv4");
    chatai::display::Notify("WI-FI", "Da luu mang nha");
}

int HexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool UrlDecode(const std::string& source, std::string& decoded) {
    decoded.clear();
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '+') {
            decoded.push_back(' ');
        } else if (source[i] == '%') {
            if (i + 2 >= source.size()) return false;
            const int high = HexValue(source[i + 1]);
            const int low = HexValue(source[i + 2]);
            if (high < 0 || low < 0) return false;
            const char value = static_cast<char>((high << 4) | low);
            if (value == '\0') return false;
            decoded.push_back(value);
            i += 2;
        } else {
            decoded.push_back(source[i]);
        }
    }
    return true;
}

bool GetFormValue(const std::string& body, const std::string& wanted,
                  std::string& value) {
    size_t start = 0;
    bool found = false;
    while (start <= body.size()) {
        const size_t end = body.find('&', start);
        const size_t pair_end = end == std::string::npos ? body.size() : end;
        const size_t equals = body.find('=', start);
        if (equals == std::string::npos || equals > pair_end) return false;

        std::string key;
        std::string decoded_value;
        if (!UrlDecode(body.substr(start, equals - start), key) ||
            !UrlDecode(body.substr(equals + 1, pair_end - equals - 1), decoded_value)) {
            return false;
        }
        if (key == wanted) {
            if (found) return false;
            value = std::move(decoded_value);
            found = true;
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return found;
}

esp_err_t ConnectFromForm(const std::string& body) {
    std::string ssid, password, token;
    if (!GetFormValue(body, "ssid", ssid) ||
        !GetFormValue(body, "password", password) ||
        !GetFormValue(body, "token", token) || token != g_form_token ||
        ssid.empty() || ssid.size() > 32 || password.size() > 64) {
        return ESP_ERR_INVALID_ARG;
    }
    return chatai::network::NetworkManager::Connect(ssid, password);
}

std::string JsonEscape(const uint8_t* value, size_t length) {
    constexpr char hex[] = "0123456789abcdef";
    std::string escaped;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = value[i];
        if (c == '"' || c == '\\') {
            escaped.push_back('\\');
            escaped.push_back(static_cast<char>(c));
        } else if (c < 0x20) {
            escaped += "\\u00";
            escaped.push_back(hex[c >> 4]);
            escaped.push_back(hex[c & 0x0f]);
        } else {
            escaped.push_back(static_cast<char>(c));
        }
    }
    return escaped;
}

void DnsServerTask(void* argument) {
    const int socket_fd = static_cast<int>(reinterpret_cast<intptr_t>(argument));
    uint8_t query[512]{};
    uint8_t response[528]{};
    while (true) {
        sockaddr_in client{};
        socklen_t client_length = sizeof(client);
        const int received = recvfrom(socket_fd, query, sizeof(query), 0,
                                      reinterpret_cast<sockaddr*>(&client), &client_length);
        if (received < 17 || !g_provisioning_started.load()) continue;
        size_t question_end = 12;
        bool valid_name = false;
        while (question_end < static_cast<size_t>(received)) {
            const uint8_t label_length = query[question_end];
            if (label_length == 0) {
                ++question_end;
                valid_name = true;
                break;
            }
            if ((label_length & 0xc0) != 0 || label_length > 63 ||
                question_end + 1 + label_length >= static_cast<size_t>(received)) break;
            question_end += 1 + label_length;
        }
        if (!valid_name || question_end + 4 > static_cast<size_t>(received)) continue;
        const uint16_t query_type =
            (static_cast<uint16_t>(query[question_end]) << 8) | query[question_end + 1];
        const uint16_t query_class =
            (static_cast<uint16_t>(query[question_end + 2]) << 8) | query[question_end + 3];
        const bool answer_a = query_type == 1 && query_class == 1;
        const size_t question_size = question_end + 4;
        std::memcpy(response, query, question_size);
        response[2] = static_cast<uint8_t>(0x80 | (query[2] & 0x01));
        response[3] = 0x80;
        response[6] = 0;
        response[7] = answer_a ? 1 : 0;
        response[8] = response[9] = response[10] = response[11] = 0;
        size_t response_size = question_size;
        if (answer_a) {
            const uint8_t answer[] = {
                0xc0, 0x0c, 0x00, 0x01, 0x00, 0x01,
                0x00, 0x00, 0x00, 0x3c, 0x00, 0x04,
                192, 168, 50, 1
            };
            std::memcpy(response + response_size, answer, sizeof(answer));
            response_size += sizeof(answer);
        }
        sendto(socket_fd, response, response_size, 0,
               reinterpret_cast<sockaddr*>(&client), client_length);
    }
}

esp_err_t StartDnsServer() {
    if (g_dns_started) return ESP_OK;
    const int socket_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_fd < 0) return ESP_FAIL;
    // Bind captive DNS only to the SoftAP address. Binding INADDR_ANY also
    // captures DNS traffic from the station interface and can poison the
    // ESP32's own lookups (including the Xiaozhi OTA endpoint).
    esp_netif_ip_info_t ap_ip_info{};
    if (g_ap_netif == nullptr ||
        esp_netif_get_ip_info(g_ap_netif, &ap_ip_info) != ESP_OK ||
        ap_ip_info.ip.addr == 0) {
        close(socket_fd);
        return ESP_FAIL;
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(53);
    address.sin_addr.s_addr = ap_ip_info.ip.addr;
    if (bind(socket_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        close(socket_fd);
        return ESP_FAIL;
    }
    timeval timeout{};
    timeout.tv_sec = 1;
    setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    if (xTaskCreate(DnsServerTask, "chatai_dns", 3072,
                    reinterpret_cast<void*>(static_cast<intptr_t>(socket_fd)),
                    3, nullptr) != pdPASS) {
        close(socket_fd);
        return ESP_ERR_NO_MEM;
    }
    g_dns_started = true;
    ESP_LOGI(kTag, "Captive portal DNS server listening on UDP port 53");
    return ESP_OK;
}

esp_err_t WifiScanHandler(httpd_req_t* request) {
    if (!g_provisioning_started.load() && !g_connected.load()) {
        httpd_resp_set_status(request, "503 Service Unavailable");
        return httpd_resp_sendstr(request, "{\"error\":\"Wi-Fi chưa sẵn sàng để quét mạng\"}");
    }
    wifi_scan_config_t scan_config{};
    scan_config.show_hidden = false;
    esp_err_t result = esp_wifi_scan_start(&scan_config, true);
    if (result != ESP_OK) {
        httpd_resp_set_status(request, "503 Service Unavailable");
        return httpd_resp_sendstr(request, "{\"error\":\"Không thể quét Wi-Fi lúc này\"}");
    }
    uint16_t count = 0;
    result = esp_wifi_scan_get_ap_num(&count);
    if (result != ESP_OK) return ESP_FAIL;
    if (count > 40) count = 40;
    std::vector<wifi_ap_record_t> records(count);
    if (count > 0) {
        result = esp_wifi_scan_get_ap_records(&count, records.data());
        if (result != ESP_OK) return ESP_FAIL;
    }
    std::string body = "{\"networks\":[";
    for (uint16_t i = 0; i < count; ++i) {
        if (i != 0) body.push_back(',');
        const size_t length = strnlen(
            reinterpret_cast<const char*>(records[i].ssid), sizeof(records[i].ssid));
        body += "{\"ssid\":\"" + JsonEscape(records[i].ssid, length) +
                "\",\"rssi\":" + std::to_string(records[i].rssi) +
                ",\"auth\":" + std::to_string(records[i].authmode) + "}";
    }
    body += "]}";
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, body.c_str(), body.size());
}

esp_err_t RootHandler(httpd_req_t* request) {
    if (!g_provisioning_started.load()) {
        httpd_resp_set_status(request, "302 Found");
        httpd_resp_set_hdr(request, "Location", "/admin");
        return httpd_resp_send(request, nullptr, 0);
    }
    const std::string page =
        R"html(<!doctype html>
<html lang="vi">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="color-scheme" content="dark">
<title>ChatAI TPIOS · Cài đặt Wi-Fi</title>
<style>
:root{color-scheme:dark;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",sans-serif;background:#090914;color:#f4f1ff}
*{box-sizing:border-box}
body{margin:0;min-height:100vh;padding:30px 16px;background:radial-gradient(ellipse at 50% -10%,#38206a 0,transparent 48%),#0c0b19}
main{max-width:460px;margin:0 auto}
header{display:flex;align-items:center;gap:12px;margin:0 2px 22px}
.mark{width:46px;height:46px;display:grid;place-items:center;border-radius:15px;background:linear-gradient(145deg,#9b5cff,#6034d6);font-size:23px}
h1{font-size:20px;margin:0}
.sub{font-size:13px;color:#aaa2c5;margin:5px 0 0}
.card{padding:21px;border:1px solid #ffffff16;border-radius:21px;background:linear-gradient(145deg,#1b1930,#151426);box-shadow:0 16px 40px #0003}
h2{font-size:16px;margin:0 0 7px}
p{font-size:13px;line-height:1.55;color:#b9b1d1}
label{display:block;font-size:13px;font-weight:650;margin:17px 0 8px}
select,input{width:100%;padding:13px;border:1px solid #ffffff20;border-radius:12px;background:#0d0c19;color:#f5f1ff;font:inherit;font-size:14px}
button{padding:12px 16px;border:0;border-radius:12px;background:linear-gradient(135deg,#9a5cff,#6739d9);color:white;font:inherit;font-size:13px;font-weight:700}
button.secondary{background:#ffffff10;border:1px solid #ffffff1a}
.actions{display:flex;gap:9px;flex-wrap:wrap;margin-top:12px}
#scanStatus{font-size:12px;color:#c9baff;min-height:1.4em}
a{color:#c4a5ff;text-decoration:none;font-size:13px}
</style>
</head>
<body>
<main>
<header><div class="mark" aria-hidden="true">✦</div><div><h1>ChatAI TPIOS</h1><p class="sub">Thiết lập kết nối mạng Wi-Fi</p></div></header>
<section class="card">
<h2>Kết nối Wi-Fi nhà anh</h2>
<p>Chọn mạng Wi-Fi và nhập mật khẩu. Web Admin trên mạng LAN hoạt động độc lập với Internet và máy chủ AI.</p>
<form id="wifiForm" method="post" action="/wifi">
<input type="hidden" name="token" value=")html" + g_form_token + R"html(">
<label for="ssid">Tên mạng Wi-Fi (SSID)</label>
<select id="ssid" name="ssid" required><option value="">Đang tìm mạng Wi-Fi...</option></select>
<div class="actions"><button type="button" class="secondary" id="scanWifi">Quét lại Wi-Fi</button></div>
<label for="password">Mật khẩu Wi-Fi</label>
<div style="display:flex;gap:9px"><input id="password" name="password" type="password" maxlength="64" autocomplete="current-password" placeholder="Nhập mật khẩu mạng" style="flex:1;min-width:0"><button type="button" class="secondary" id="togglePassword">Hiện</button></div>
<div class="actions"><button type="submit">Lưu và kết nối</button></div>
</form>
<p id="scanStatus" role="status" aria-live="polite">Đang quét các mạng Wi-Fi xung quanh...</p>
<p id="wifiStatus" role="status" aria-live="polite"></p>
<p><a href="/admin">Mở trang quản trị ChatAI TPIOS</a></p>
</section>
</main>
<script>
const list=document.getElementById("ssid");
const status=document.getElementById("scanStatus");
async function scanWifi(){
  status.textContent="Đang quét Wi-Fi...";
  try{
    const response=await fetch("/api/wifi/scan",{cache:"no-store"});
    if(!response.ok)throw new Error("Không quét được Wi-Fi (HTTP "+response.status+")");
    const data=await response.json();
    const previous=list.value;
    list.replaceChildren();
    for(const network of data.networks||[]){
      const option=document.createElement("option");
      option.value=network.ssid;
      option.textContent=network.ssid+" ("+network.rssi+" dBm)";
      list.appendChild(option);
    }
    if(!list.options.length){
      const option=document.createElement("option");
      option.value="";
      option.textContent="Không tìm thấy mạng Wi-Fi";
      list.appendChild(option);
    }else if(Array.from(list.options).some(option=>option.value===previous)){
      list.value=previous;
    }
    status.textContent="Tìm thấy "+(data.networks||[]).length+" mạng Wi-Fi.";
  }catch(error){status.textContent=error.message;}
}
document.getElementById("scanWifi").addEventListener("click",scanWifi);
const form=document.getElementById("wifiForm");
const wifiStatus=document.getElementById("wifiStatus");
const passwordInput=document.getElementById("password");
const togglePassword=document.getElementById("togglePassword");
togglePassword.addEventListener("click",()=>{
  const visible=passwordInput.type==="password";
  passwordInput.type=visible?"text":"password";
  togglePassword.textContent=visible?"Ẩn":"Hiện";
});
form.addEventListener("submit",async event=>{
  event.preventDefault();
  wifiStatus.textContent="Đang gửi cấu hình Wi-Fi...";
  try{
    const response=await fetch("/wifi",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:new URLSearchParams(new FormData(form))});
    if(!response.ok)throw new Error("Không gửi được cấu hình Wi-Fi (HTTP "+response.status+")");
    wifiStatus.textContent="Đã nhận thông tin. Đang kết nối router...";
    pollWifiStatus();
  }catch(error){wifiStatus.textContent=error.message;}
});
async function pollWifiStatus(){
  try{
    const response=await fetch("/api/wifi/status",{cache:"no-store"});
    if(!response.ok)throw new Error("Không đọc được trạng thái Wi-Fi");
    const state=await response.json();
    wifiStatus.textContent=state.message;
    if(state.state===1||state.state===2)setTimeout(pollWifiStatus,1500);
    else if(state.state===3){
      wifiStatus.textContent=state.message+" IP router: "+state.ip+
        ". Web Admin vẫn truy cập được qua Wi-Fi ChatAI-TPIOS tại http://192.168.50.1/admin hoặc qua router tại http://"+state.ip+"/admin.";
    }
  }catch(error){
    wifiStatus.textContent=error.message;
    setTimeout(pollWifiStatus,3000);
  }
}
scanWifi();
</script>
</body>
</html>)html";
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    return httpd_resp_send(request, page.c_str(), HTTPD_RESP_USE_STRLEN);
}

esp_err_t WifiPostHandler(httpd_req_t* request) {
    if (request->content_len == 0 || request->content_len > kMaxFormLength) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Kích thước biểu mẫu không hợp lệ");
        return ESP_FAIL;
    }

    std::string body(request->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(
            request, body.data() + received, body.size() - received);
        if (count <= 0) {
            httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Dữ liệu biểu mẫu chưa đầy đủ");
            return ESP_FAIL;
        }
        received += static_cast<size_t>(count);
    }

    if (ConnectFromForm(body) != ESP_OK) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Thông tin Wi-Fi không hợp lệ");
        return ESP_FAIL;
    }

    chatai::display::Notify("WI-FI", "Dang ket noi");
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, "{\"accepted\":true}");
}

esp_err_t WifiStatusHandler(httpd_req_t* request) {
    const int state = g_wifi_setup_state.load();
    const int reason = g_wifi_disconnect_reason.load();
    const char* message = "Chưa cấu hình Wi-Fi.";
    switch (state) {
        case 1: message = "Đang kết nối router Wi-Fi..."; break;
        case 2: message = "Đã nhận IP từ router; đang lưu cấu hình Wi-Fi..."; break;
        case 3: message = "Đã kết nối router và lưu cấu hình Wi-Fi. Máy chủ AI được kiểm tra riêng."; break;
        case 4:
            if (reason == WIFI_REASON_AUTH_FAIL ||
                reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                reason == WIFI_REASON_HANDSHAKE_TIMEOUT) {
                message = "Sai mật khẩu Wi-Fi hoặc router từ chối xác thực. Anh kiểm tra mật khẩu và thử lại.";
            } else if (reason == WIFI_REASON_NO_AP_FOUND) {
                message = "Không tìm thấy mạng Wi-Fi đã chọn. Anh kiểm tra SSID và thử lại.";
            } else {
                message = "Router không chấp nhận kết nối Wi-Fi. Anh kiểm tra mạng và thử lại.";
            }
            break;
        case 5: message = "Wi-Fi nhà vẫn kết nối và đã lưu. Endpoint api.tenclass.net chưa truy cập được; Web Admin qua LAN vẫn độc lập."; break;
        default: break;
    }
    const std::string ip = chatai::network::NetworkManager::GetIpAddress();
    char body[384]{};
    std::snprintf(body, sizeof(body),
                  "{\"state\":%d,\"message\":\"%s\",\"ip\":\"%s\"}",
                  state, message, ip.c_str());
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, body);
}

esp_err_t StartHttpServer() {
    if (g_http_server != nullptr) return ESP_OK;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 40;
    config.lru_purge_enable = true;
    config.uri_match_fn = httpd_uri_match_wildcard;

    char config_detail[192]{};
    std::snprintf(config_detail, sizeof(config_detail),
                  "port=%u stack=%u priority=%u sockets=%u uri_limit=%u recv_timeout=%u send_timeout=%u",
                  static_cast<unsigned>(config.server_port),
                  static_cast<unsigned>(config.stack_size),
                  static_cast<unsigned>(config.task_priority),
                  static_cast<unsigned>(config.max_open_sockets),
                  static_cast<unsigned>(config.max_uri_handlers),
                  static_cast<unsigned>(config.recv_wait_timeout),
                  static_cast<unsigned>(config.send_wait_timeout));
    chatai::diagnostics::Add("HTTP_SERVER", "CONFIG", config_detail);

    esp_err_t result = httpd_start(&g_http_server, &config);
    if (result != ESP_OK) {
        chatai::diagnostics::Add("HTTP_SERVER", "FAIL", esp_err_to_name(result));
        ESP_LOGE(kTag, "HTTP server start failed: %s", esp_err_to_name(result));
        return result;
    }
    chatai::diagnostics::Add("HTTP_SERVER", "STARTED", "HTTP server task is running");

    httpd_uri_t root_uri{};
    root_uri.uri = "/";
    root_uri.method = HTTP_GET;
    root_uri.handler = RootHandler;

    httpd_uri_t wifi_uri{};
    wifi_uri.uri = "/wifi";
    wifi_uri.method = HTTP_POST;
    wifi_uri.handler = WifiPostHandler;

    httpd_uri_t wifi_scan_uri{};
    wifi_scan_uri.uri = "/api/wifi/scan";
    wifi_scan_uri.method = HTTP_GET;
    wifi_scan_uri.handler = WifiScanHandler;

    httpd_uri_t wifi_status_uri{};
    wifi_status_uri.uri = "/api/wifi/status";
    wifi_status_uri.method = HTTP_GET;
    wifi_status_uri.handler = WifiStatusHandler;

    httpd_uri_t captive_uri{};
    captive_uri.uri = "/*";
    captive_uri.method = HTTP_GET;
    captive_uri.handler = RootHandler;

    result = httpd_register_uri_handler(g_http_server, &root_uri);
    if (result == ESP_OK) result = httpd_register_uri_handler(g_http_server, &wifi_uri);
    if (result == ESP_OK) result = httpd_register_uri_handler(g_http_server, &wifi_scan_uri);
    if (result == ESP_OK) result = httpd_register_uri_handler(g_http_server, &wifi_status_uri);
    if (result == ESP_OK) result = chatai::web_admin::RegisterRoutes(g_http_server, g_form_token);
    if (result == ESP_OK) result = httpd_register_uri_handler(g_http_server, &captive_uri);
    if (result != ESP_OK) {
        chatai::diagnostics::Add("HTTP_SERVER", "ROUTE_FAIL", esp_err_to_name(result));
        ESP_LOGE(kTag, "HTTP route registration failed: %s", esp_err_to_name(result));
        httpd_stop(g_http_server);
        g_http_server = nullptr;
    } else {
        chatai::diagnostics::Add("HTTP_SERVER", "ROUTES_READY",
                                 "registered=32 uri_limit=40 (base=5 admin=27)");
    }
    return result;
}

esp_err_t StartProvisioning() {
    std::lock_guard<std::mutex> provisioning_lock(g_provisioning_mutex);
    // Do not restart AP DHCP or rewrite its configuration on every STA
    // disconnect; that would evict the phone managing the device.
    // In AP+STA mode the driver keeps both interfaces on the shared channel.
    if (g_provisioning_started.load()) return ESP_OK;
    g_provisioning_started.store(true);

    if (g_ap_netif == nullptr) {
        g_ap_netif = esp_netif_create_default_wifi_ap();
        if (g_ap_netif == nullptr) {
            g_provisioning_started.store(false);
            return ESP_FAIL;
        }
    }

    esp_netif_ip_info_t ap_ip_info{};
    IP4_ADDR(&ap_ip_info.ip, 192, 168, 50, 1);
    IP4_ADDR(&ap_ip_info.gw, 192, 168, 50, 1);
    IP4_ADDR(&ap_ip_info.netmask, 255, 255, 255, 0);
    esp_netif_dhcps_stop(g_ap_netif);
    esp_err_t result = esp_netif_set_ip_info(g_ap_netif, &ap_ip_info);
    if (result == ESP_OK) result = esp_netif_dhcps_start(g_ap_netif);
    if (result != ESP_OK) {
        g_provisioning_started.store(false);
        return result;
    }

    uint8_t mac[6]{};
    result = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (result != ESP_OK) {
        g_provisioning_started.store(false);
        return result;
    }

    char ssid[33]{};
    std::snprintf(ssid, sizeof(ssid), "ChatAI-TPIOS-%02X%02X%02X", mac[3], mac[4], mac[5]);
    g_provisioning_ssid = ssid;

    wifi_config_t ap_config{};
    std::memcpy(ap_config.ap.ssid, g_provisioning_ssid.data(),
                g_provisioning_ssid.size());
    ap_config.ap.ssid_len = g_provisioning_ssid.size();
    ap_config.ap.channel = 1;
    ap_config.ap.max_connection = 2;
    ap_config.ap.authmode = WIFI_AUTH_OPEN;
    ap_config.ap.pmf_cfg.required = false;

    result = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (result == ESP_OK) result = esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    if (result == ESP_OK) result = StartDnsServer();
    if (result != ESP_OK) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        g_provisioning_started.store(false);
        return result;
    }

    ESP_LOGI(kTag, "Open Wi-Fi management AP started: ssid=%s ip=192.168.50.1",
             g_provisioning_ssid.c_str());
    chatai::diagnostics::Add("WIFI_RECOVERY", "AP_STARTED",
                             g_provisioning_ssid.c_str());
    return ESP_OK;
}

esp_err_t StopProvisioning() {
    std::lock_guard<std::mutex> provisioning_lock(g_provisioning_mutex);
    if (!g_provisioning_started.load()) return ESP_OK;

    const esp_err_t result = esp_wifi_set_mode(WIFI_MODE_STA);
    if (result == ESP_OK) {
        g_provisioning_started.store(false);
        ESP_LOGI(kTag, "Wi-Fi setup AP stopped; station-only mode restored");
        chatai::diagnostics::Add(
            "WIFI_RECOVERY", "AP_STOPPED",
            "Router connectivity verified; STA-only mode restored");
    }
    return result;
}

void EventHandler(void*, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        if (g_has_credentials) {
            MarkStaOutageStarted();
            g_reconnect_attempts.store(0);
            g_next_reconnect_ticks.store(0);
            const esp_err_t connect_result = esp_wifi_connect();
            if (connect_result != ESP_OK) {
                ESP_LOGW(kTag, "Initial saved Wi-Fi connect request failed: %s", esp_err_to_name(connect_result));
                g_next_reconnect_ticks.store(xTaskGetTickCount() + pdMS_TO_TICKS(1000));
            }
        }
        return;
    }

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (g_expected_reconfigure_disconnect.exchange(false)) {
            const bool was_connected = g_connected.exchange(false);
            g_internet_available.store(false);
            if (was_connected) NotifyConnectionState(false);
            ESP_LOGI(kTag, "Wi-Fi disconnected for credential reconfiguration");
            return;
        }

        const bool was_connected = g_connected.exchange(false);
        g_sta_connected_since_ticks.store(0);
        g_internet_available.store(false);
        if (was_connected) NotifyConnectionState(false);
        const auto* disconnected = static_cast<const wifi_event_sta_disconnected_t*>(event_data);
        const int reason = disconnected != nullptr ? disconnected->reason : 0;
        if (g_connection_pending.load()) {
            g_wifi_disconnect_reason.store(reason);
            // APSTA shares one radio channel between the setup AP and router.
            // Some routers temporarily reject the first association while the
            // station follows the router channel. Retry once after a short
            // delay before treating the submitted credentials as invalid.
            if (g_reconnect_attempts.fetch_add(1) == 0) {
                g_next_reconnect_ticks.store(
                    xTaskGetTickCount() + pdMS_TO_TICKS(3000));
                chatai::diagnostics::Add(
                    "WIFI", "FIRST_ATTEMPT_RETRY",
                    "STA disconnected during provisioning; retry scheduled in 3000 ms");
                ESP_LOGW(kTag,
                         "Wi-Fi provisioning attempt disconnected (reason=%d); retrying once in 3000 ms",
                         reason);
                return;
            }

            if (g_connection_pending.exchange(false)) {
                g_next_reconnect_ticks.store(0);
                g_wifi_setup_state.store(4);
                chatai::diagnostics::Add(
                    "WIFI", "FAIL",
                    "Wi-Fi connection failed after one delayed retry");
                chatai::display::Notify("WI-FI", "Ket noi that bai");

                // Restore provisioning access so the user can correct credentials.
                const esp_err_t ap_result = StartProvisioning();
                if (ap_result != ESP_OK) {
                    ESP_LOGE(kTag, "Could not restore Wi-Fi setup AP after connection failure: %s",
                             esp_err_to_name(ap_result));
                }
            }
            return;
        }
        g_wifi_disconnect_reason.store(reason);
        const bool authentication_failed =
            reason == WIFI_REASON_AUTH_FAIL ||
            reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
            reason == WIFI_REASON_HANDSHAKE_TIMEOUT;
        if (g_has_credentials.load() && authentication_failed) {
            g_wifi_setup_state.store(4);
            g_next_reconnect_ticks.store(0);
            MarkStaOutageStarted();
            chatai::diagnostics::Add(
                "WIFI", "SAVED_CREDENTIALS_REJECTED",
                "Saved router credentials failed authentication; setup AP recovery requested");
            chatai::display::Notify("WI-FI", "Mat khau da doi");
            const esp_err_t ap_result = StartProvisioning();
            if (ap_result != ESP_OK) {
                ESP_LOGE(kTag, "Could not restore setup AP after saved credential rejection: %s",
                         esp_err_to_name(ap_result));
                chatai::diagnostics::Add(
                    "WIFI_RECOVERY", "AP_AUTH_RECOVERY_FAILED", esp_err_to_name(ap_result));
            }
            return;
        }
        MarkStaOutageStarted();
        ESP_LOGW(kTag, "Wi-Fi disconnected; reason=%d", reason);
        chatai::diagnostics::Add("WIFI", "DISCONNECTED", "station connection lost; reconnect worker scheduled");
        if (g_has_credentials.load()) {
            // Keep the station in STA-only mode while reconnecting. Starting
            // APSTA on every disconnect can force channel changes during
            // association and recreate the instability this mode avoids.
            const uint8_t attempt = g_reconnect_attempts.load();
            const uint32_t backoff_ms = std::min<uint32_t>(
                1000u << std::min<unsigned>(attempt > 0 ? attempt - 1 : 0, 5), 30000u);
            g_next_reconnect_ticks.store(xTaskGetTickCount() + pdMS_TO_TICKS(backoff_ms));
        } else if (g_initialized) {
            const esp_err_t result = StartProvisioning();
            if (result != ESP_OK) {
                ESP_LOGE(kTag, "Could not start Wi-Fi provisioning: %s", esp_err_to_name(result));
            }
        }
        return;
    }

    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const auto* event = static_cast<const ip_event_got_ip_t*>(event_data);
        g_next_reconnect_ticks.store(0);
        const bool was_connected = g_connected.exchange(true);
        if (!was_connected) {
            TickType_t connected_since = xTaskGetTickCount();
            if (connected_since == 0) connected_since = 1;
            g_sta_connected_since_ticks.store(connected_since);
            NotifyConnectionState(true);
        }
        ESP_LOGI(kTag, "Wi-Fi received IPv4: " IPSTR " gateway: " IPSTR,
                 IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.gw));
        chatai::diagnostics::Add("WIFI", "OK", "STA connected and received IPv4 address");
        if (g_connection_pending.load()) {
            g_wifi_setup_state.store(2);
            chatai::display::Notify("WI-FI", "Dang luu mang Wi-Fi");
            SavePendingCredentials();
        } else if (g_has_credentials.load()) {
            // A saved network reconnects directly; IPv4 is sufficient for
            // Web Admin and must not wait for DNS or an AI-server probe.
            g_wifi_setup_state.store(3);
        }
        return;
    }

    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_LOST_IP) {
        const bool was_connected = g_connected.exchange(false);
        g_sta_connected_since_ticks.store(0);
        g_internet_available.store(false);
        if (was_connected) NotifyConnectionState(false);
        MarkStaOutageStarted();
        ESP_LOGW(kTag, "Wi-Fi station lost its IPv4 address");
        chatai::diagnostics::Add("WIFI", "FAIL", "station lost IPv4 address");
        if (g_has_credentials.load() && !g_connection_pending.load()) {
            // Retry the saved station first. The recovery AP is deferred until
            // the existing outage timer expires instead of forcing APSTA now.
            g_next_reconnect_ticks.store(xTaskGetTickCount() + pdMS_TO_TICKS(1000));
        }
    }
}
}  // namespace

namespace chatai::network {

esp_err_t NetworkManager::ClearSavedCredentials() {
    esp_err_t result = EraseCredentialNamespace(kNvsNamespace);
    if (result == ESP_OK) result = EraseCredentialNamespace("wifi");
    return result;
}

esp_err_t NetworkManager::Initialize() {
    if (g_initialized) return ESP_OK;

    std::string ssid, password;
    g_has_credentials = LoadCredentials(ssid, password);
    g_sta_netif = esp_netif_create_default_wifi_sta();
    if (g_sta_netif == nullptr) return ESP_FAIL;

    wifi_init_config_t wifi_init_config = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t result = esp_wifi_init(&wifi_init_config);
    if (result != ESP_OK) return result;

    result = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (result != ESP_OK) return result;

    result = esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &EventHandler, nullptr, &g_wifi_handler);
    if (result != ESP_OK) return result;
    result = esp_event_handler_instance_register(
        IP_EVENT, ESP_EVENT_ANY_ID, &EventHandler, nullptr, &g_ip_handler);
    if (result != ESP_OK) return result;

    result = esp_wifi_set_mode(WIFI_MODE_STA);
    if (result != ESP_OK) return result;

    if (g_has_credentials) {
        wifi_config_t config{};
        std::memcpy(config.sta.ssid, ssid.data(), ssid.size());
        std::memcpy(config.sta.password, password.data(), password.size());
        config.sta.threshold.authmode =
            password.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
        config.sta.pmf_cfg.capable = true;
        config.sta.pmf_cfg.required = false;
        result = esp_wifi_set_config(WIFI_IF_STA, &config);
        if (result != ESP_OK) return result;
    }

    // Mark the manager ready before starting Wi-Fi: STA events may arrive
    // immediately from esp_wifi_start(), and must be able to start fallback AP.
    g_initialized = true;
    result = esp_wifi_start();
    if (result != ESP_OK) {
        g_initialized = false;
        return result;
    }

    char token[17]{};
    std::snprintf(token, sizeof(token), "%08lx%08lx",
                  static_cast<unsigned long>(esp_random()),
                  static_cast<unsigned long>(esp_random()));
    g_form_token = token;

    // Match the earlier ChatAI Wi-Fi behavior: saved credentials start in
    // STA-only mode. APSTA is used only when the user must provision Wi-Fi.
    if (!g_has_credentials.load()) {
        result = StartProvisioning();
        if (result != ESP_OK) return result;
    }

    result = StartHttpServer();
    if (result != ESP_OK) return result;

    if (xTaskCreate(InternetCheckTask, "chatai_netcheck", 4096,
                    nullptr, 4, nullptr) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(WifiReconnectTask, "chatai_wifi_retry", 3072,
                    nullptr, 4, nullptr) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    if (g_has_credentials.load()) {
        ESP_LOGI(kTag, "Wi-Fi STA-only initialized; connecting with saved router credentials");
        chatai::diagnostics::Add("WIFI", "STA_READY",
                                 "Saved router credentials loaded; SoftAP is not started");
    } else {
        ESP_LOGI(kTag, "No saved Wi-Fi network; APSTA setup mode started for provisioning");
    }
    return ESP_OK;
}

esp_err_t NetworkManager::Connect(
    const std::string& ssid, const std::string& password) {
    if (!g_initialized) return ESP_ERR_INVALID_STATE;
    if (ssid.empty() || ssid.size() > 32 || password.size() > 64) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_config_t config{};
    std::memcpy(config.sta.ssid, ssid.data(), ssid.size());
    std::memcpy(config.sta.password, password.data(), password.size());
    config.sta.threshold.authmode =
        password.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;

    g_has_credentials.store(false);
    g_connection_pending.store(false);
    g_sta_outage_started_ticks.store(0);
    g_sta_connected_since_ticks.store(0);
    g_next_ap_retry_ticks.store(0);

    // esp_wifi_disconnect() emits WIFI_EVENT_STA_DISCONNECTED asynchronously
    // when the station is associated. Mark that specific event before asking
    // the driver to disconnect so it cannot be mistaken for rejection of the
    // credentials that are about to be installed.
    wifi_ap_record_t current_ap{};
    const bool was_associated = esp_wifi_sta_get_ap_info(&current_ap) == ESP_OK;
    if (was_associated) {
        g_expected_reconfigure_disconnect.store(true);
    }
    const esp_err_t disconnect_result = esp_wifi_disconnect();
    if (disconnect_result != ESP_OK && was_associated) {
        g_expected_reconfigure_disconnect.store(false);
    }

    esp_err_t result = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (result != ESP_OK) return result;
    {
        std::lock_guard<std::mutex> lock(g_pending_credentials_mutex);
        g_pending_ssid = ssid;
        g_pending_password = password;
    }
    g_wifi_disconnect_reason.store(0);
    g_wifi_setup_state.store(1);
    g_connection_pending.store(true);
    g_next_reconnect_ticks.store(0);
    g_reconnect_attempts.store(0);
    const bool was_connected = g_connected.exchange(false);
    g_internet_available.store(false);
    if (was_connected) NotifyConnectionState(false);

    const esp_err_t connect_result = esp_wifi_connect();
    if (connect_result != ESP_OK) {
        g_connection_pending.store(false);
        g_wifi_setup_state.store(4);
        chatai::diagnostics::Add("WIFI", "FAIL",
                                 "Wi-Fi connect request rejected by driver");
        chatai::display::Notify("WI-FI", "Khong the bat dau ket noi");

        // A synchronous driver error does not guarantee a later
        // WIFI_EVENT_STA_DISCONNECTED callback. Restore setup access here.
        const esp_err_t ap_result = StartProvisioning();
        if (ap_result != ESP_OK) {
            ESP_LOGE(kTag, "Could not start Wi-Fi setup AP after connect request failure: %s",
                     esp_err_to_name(ap_result));
        }
        return connect_result;
    }
    return ESP_OK;
}


void NetworkManager::SetConnectionCallback(ConnectionCallback callback) {
    {
        std::lock_guard<std::mutex> lock(g_connection_callback_mutex);
        g_connection_callback = std::move(callback);
    }
    // NetworkManager is initialized before Xiaozhi Application. Replay the
    // current connected state so activation is not missed on startup.
    if (IsConnected()) NotifyConnectionState(true);
}

bool NetworkManager::IsConnected() {
    return g_connected.load();
}

bool NetworkManager::IsInternetAvailable() {
    return g_internet_available.load();
}

std::string NetworkManager::GetIpAddress() {
    if (!g_connected.load() || g_sta_netif == nullptr) return {};
    esp_netif_ip_info_t ip_info{};
    if (esp_netif_get_ip_info(g_sta_netif, &ip_info) != ESP_OK) return {};
    char address[16]{};
    std::snprintf(address, sizeof(address), IPSTR, IP2STR(&ip_info.ip));
    return address;
}

std::string NetworkManager::GetGatewayAddress() {
    if (!g_connected.load() || g_sta_netif == nullptr) return {};
    esp_netif_ip_info_t ip_info{};
    if (esp_netif_get_ip_info(g_sta_netif, &ip_info) != ESP_OK ||
        ip_info.gw.addr == 0) return {};
    char address[16]{};
    std::snprintf(address, sizeof(address), IPSTR, IP2STR(&ip_info.gw));
    return address;
}


std::string NetworkManager::GetSsid() {
    if (!g_connected.load()) return {};
    wifi_config_t config{};
    if (esp_wifi_get_config(WIFI_IF_STA, &config) != ESP_OK) return {};
    std::string ssid;
    for (const char value : config.sta.ssid) {
        if (value == '\0') break;
        ssid.push_back(value);
    }
    return ssid;
}

int NetworkManager::GetRssi() {
    if (!g_connected.load()) return 0;
    wifi_ap_record_t record{};
    return esp_wifi_sta_get_ap_info(&record) == ESP_OK ? record.rssi : 0;
}

std::string NetworkManager::GetDnsAddress() {
    if (!g_connected.load() || g_sta_netif == nullptr) return {};
    esp_netif_dns_info_t dns{};
    if (esp_netif_get_dns_info(g_sta_netif, ESP_NETIF_DNS_MAIN, &dns) != ESP_OK) return {};
    char address[16]{};
    std::snprintf(address, sizeof(address), IPSTR, IP2STR(&dns.ip.u_addr.ip4));
    return address;
}

std::string NetworkManager::GetSoftApIpAddress() {
    if (g_ap_netif == nullptr || !g_provisioning_started.load()) return {};
    esp_netif_ip_info_t info{};
    if (esp_netif_get_ip_info(g_ap_netif, &info) != ESP_OK || info.ip.addr == 0) return {};
    char address[16]{};
    std::snprintf(address, sizeof(address), IPSTR, IP2STR(&info.ip));
    return address;
}

int NetworkManager::GetDnsProbeState() { return g_last_dns_state.load(); }
int NetworkManager::GetTcp443ProbeState() { return g_last_tcp_state.load(); }

bool NetworkManager::IsProvisioningActive() {
    return g_provisioning_started.load();
}

bool NetworkManager::HasSavedCredentials() {
    return g_has_credentials.load();
}

std::string NetworkManager::GetProvisioningSsid() {
    return g_provisioning_ssid;
}

}  // namespace chatai::network
