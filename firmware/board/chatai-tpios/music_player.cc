#include "music_player.h"

#include "application.h"
#include "audio_service.h"
#include "settings.h"
#include "device_state.h"
#include "web_admin_server.h"

#include <decoder/impl/esp_mp3_dec.h>
#include <esp_audio_simple_dec.h>
#include <esp_ae_rate_cvt.h>
#include <esp_audio_types.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/inet.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <cJSON.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <esp_system.h>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace chatai::music {
namespace {
constexpr char TAG[] = "Music";
constexpr size_t kMaxApiResponse = 48 * 1024;
constexpr size_t kMaxTestResponse = 24 * 1024;
constexpr size_t kMaxTracks = 30;
constexpr int kHttpTimeoutMs = 9000;
constexpr int kOutputRate = 24000;

struct Track {
    std::string title;
    std::string artist;
    std::string url;
    std::string license;
};

struct ParsedUrl {
    std::string host;
    std::string ip;
    std::string path;
    std::string query;
};

struct HttpContext {
    std::string body;
    std::string content_type;
    size_t max_body = kMaxApiResponse;
    bool collect_body = true;
    bool oversized = false;
    bool truncated = false;
    std::string error;
    class MusicManager* manager = nullptr;
    uint32_t generation = 0;
    esp_audio_simple_dec_handle_t decoder = nullptr;
    esp_ae_rate_cvt_handle_t resampler = nullptr;
    std::vector<uint8_t> pcm_buffer;
    esp_audio_simple_dec_info_t decoder_info{};
    bool decoder_info_ready = false;
};

bool IsPrivateOrReservedV4(uint32_t address) {
    const uint32_t a = (address >> 24) & 0xff;
    const uint32_t b = (address >> 16) & 0xff;
    const uint32_t c = (address >> 8) & 0xff;
    return a == 0 || a == 10 || a == 127 || a >= 224 ||
           (a == 100 && b >= 64 && b <= 127) ||
           (a == 169 && b == 254) ||
           (a == 172 && b >= 16 && b <= 31) ||
           (a == 192 && (b == 168 || (b == 0 && c == 0) ||
                         (b == 0 && c == 2) || (b == 88 && c == 99))) ||
           (a == 198 && (b == 18 || b == 19 || (b == 51 && c == 100))) ||
           (a == 203 && b == 0 && c == 113) ||
           a == 240;
}

bool ParseAndResolveUrl(const std::string& url, ParsedUrl& parsed, std::string& error, bool allow_signed_query = false) {
    if (url.size() < 12 || url.size() > 1024 || url.rfind("https://", 0) != 0 ||
        std::any_of(url.begin(), url.end(), [](unsigned char ch) {
            return ch <= 0x20 || ch == 0x7f || ch == '\\';
        })) {
        error = "Chỉ hỗ trợ URL HTTPS hợp lệ, không chứa ký tự điều khiển hoặc backslash.";
        return false;
    }
    const size_t authority_start = 8;
    const size_t authority_end = url.find_first_of("/?#", authority_start);
    const std::string authority = url.substr(
        authority_start,
        authority_end == std::string::npos ? std::string::npos : authority_end - authority_start);
    if (authority.empty() || authority.find('@') != std::string::npos ||
        authority.find('[') != std::string::npos || authority.find(']') != std::string::npos) {
        error = "URL không được chứa thông tin đăng nhập hoặc IPv6 literal.";
        return false;
    }

    std::string host = authority;
    const size_t colon = host.find(':');
    if (colon != std::string::npos) {
        if (host.substr(colon) != ":443") {
            error = "Chỉ hỗ trợ HTTPS cổng 443.";
            return false;
        }
        host.resize(colon);
    }
    if (host.empty() || host.find_first_of(" \t\r\n\\") != std::string::npos) {
        error = "Tên máy chủ trong URL không hợp lệ.";
        return false;
    }
    std::string lower_host = host;
    std::transform(lower_host.begin(), lower_host.end(), lower_host.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (lower_host == "localhost" ||
        (lower_host.size() >= 6 &&
         lower_host.compare(lower_host.size() - 6, 6, ".local") == 0)) {
        error = "Không cho phép localhost hoặc tên miền mạng nội bộ.";
        return false;
    }

    const std::string lower_url = [&]() {
        std::string value = url;
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return value;
    }();
    if (!allow_signed_query &&
        (lower_url.find("api_key=") != std::string::npos ||
         lower_url.find("apikey=") != std::string::npos ||
         lower_url.find("token=") != std::string::npos ||
         lower_url.find("access_token=") != std::string::npos ||
         lower_url.find("?key=") != std::string::npos ||
         lower_url.find("&key=") != std::string::npos)) {
        error = "Không đặt API key hoặc token trong query URL; hãy dùng trường API Key.";
        return false;
    }

    parsed.host = host;
    parsed.path = "/";
    parsed.query.clear();
    if (authority_end != std::string::npos) {
        if (url[authority_end] == '#') {
            error = "URL fragment không được hỗ trợ.";
            return false;
        }
        size_t query_at = url.find('?', authority_end);
        size_t fragment_at = url.find('#', authority_end);
        if (fragment_at != std::string::npos) {
            error = "URL fragment không được hỗ trợ.";
            return false;
        }
        if (url[authority_end] == '/') {
            const size_t path_end = query_at == std::string::npos ? url.size() : query_at;
            parsed.path = url.substr(authority_end, path_end - authority_end);
        }
        if (query_at != std::string::npos) parsed.query = url.substr(query_at + 1);
    }

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    const int dns = getaddrinfo(host.c_str(), "443", &hints, &result);
    if (dns != 0 || result == nullptr) {
        if (result) freeaddrinfo(result);
        error = "Không phân giải được DNS của API.";
        return false;
    }

    bool found_public = false;
    std::string selected_ip;
    for (addrinfo* item = result; item != nullptr; item = item->ai_next) {
        if (item->ai_family != AF_INET || item->ai_addr == nullptr) continue;
        const auto* address = reinterpret_cast<const sockaddr_in*>(item->ai_addr);
        const uint32_t host_order = ntohl(address->sin_addr.s_addr);
        if (IsPrivateOrReservedV4(host_order)) {
            freeaddrinfo(result);
            error = "API trỏ đến địa chỉ IP riêng tư hoặc dành riêng; đã chặn kết nối.";
            return false;
        }
        if (!found_public) {
            char ip[INET_ADDRSTRLEN] = {};
            if (inet_ntop(AF_INET, &address->sin_addr, ip, sizeof(ip)) == nullptr) continue;
            selected_ip = ip;
            found_public = true;
        }
    }
    freeaddrinfo(result);
    if (!found_public) {
        error = "API không có địa chỉ IPv4 công khai.";
        return false;
    }
    parsed.ip = selected_ip;
    return true;
}

bool IsValidHttpsSyntax(const std::string& url, std::string& error) {
    if (url.empty()) {
        error = "Vui lòng nhập API URL.";
        return false;
    }
    if (url.size() > 1024 || url.rfind("https://", 0) != 0 ||
        url.find('@') != std::string::npos || url.find('#') != std::string::npos ||
        std::any_of(url.begin(), url.end(), [](unsigned char ch) { return ch <= 0x20 || ch == 0x7f; })) {
        error = "API phải là URL HTTPS hợp lệ, không chứa user/password, fragment hoặc ký tự điều khiển.";
        return false;
    }
    return true;
}

std::string PercentEncode(const std::string& value) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string result;
    for (unsigned char ch : value) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            result.push_back(static_cast<char>(ch));
        } else {
            result.push_back('%');
            result.push_back(hex[ch >> 4]);
            result.push_back(hex[ch & 0x0f]);
        }
    }
    return result;
}

std::string GetString(const cJSON* object, std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
        if (cJSON_IsString(item) && item->valuestring && item->valuestring[0]) {
            return item->valuestring;
        }
    }
    return {};
}

std::string GetFirstString(const cJSON* object, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (cJSON_IsString(item) && item->valuestring && item->valuestring[0]) return item->valuestring;
    if (cJSON_IsArray(item)) {
        cJSON* value = nullptr;
        cJSON_ArrayForEach(value, item) {
            if (cJSON_IsString(value) && value->valuestring && value->valuestring[0]) return value->valuestring;
        }
    }
    return {};
}

bool IsAllowedArchiveLicense(const std::string& license) {
    std::string lower = license;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    const std::string by_path = "creativecommons.org/licenses/by/";
    const size_t by = lower.find(by_path);
    if (by != std::string::npos) {
        const size_t version = by + by_path.size();
        return version < lower.size() &&
               std::isdigit(static_cast<unsigned char>(lower[version])) != 0;
    }
    return lower.find("creativecommons.org/publicdomain/zero/1.0") != std::string::npos;
}

std::string EscapeLucenePhrase(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size() + 8);
    for (unsigned char ch : value) {
        if (ch < 0x20 || ch == 0x7f) continue;
        if (ch == '\\' || ch == '"') escaped.push_back('\\');
        escaped.push_back(static_cast<char>(ch));
    }
    return escaped;
}

bool IsArchiveIdentifier(const std::string& identifier) {
    if (identifier.empty() || identifier.size() > 128 || identifier == "." || identifier == "..") return false;
    return std::all_of(identifier.begin(), identifier.end(), [](unsigned char ch) {
        return std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.';
    });
}

bool IsArchiveMp3(const std::string& name, const std::string& format) {
    std::string lower_name = name, lower_format = format;
    std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    std::transform(lower_format.begin(), lower_format.end(), lower_format.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return (lower_name.size() >= 4 && lower_name.compare(lower_name.size() - 4, 4, ".mp3") == 0) ||
           lower_format.find("mp3") != std::string::npos;
}

const cJSON* FindTrackArray(const cJSON* root, int depth = 0) {
    if (!root || depth > 3) return nullptr;
    if (cJSON_IsArray(root)) return root;
    for (const char* key : {"tracks", "items", "results", "songs", "data"}) {
        const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
        if (cJSON_IsArray(item)) return item;
        if (cJSON_IsObject(item)) {
            if (const cJSON* nested = FindTrackArray(item, depth + 1)) return nested;
        }
    }
    return nullptr;
}


bool IsEmptyTrackList(const std::string& body) {
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    if (!root) return false;
    const cJSON* array = FindTrackArray(root);
    const bool empty = array && cJSON_GetArraySize(array) == 0;
    cJSON_Delete(root);
    return empty;
}

bool IsValidJsonDocument(const std::string& body) {
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    if (!root) return false;
    cJSON_Delete(root);
    return true;
}

bool ParseTracks(const std::string& body, std::vector<Track>& tracks) {
    cJSON* root = cJSON_ParseWithLength(body.data(), body.size());
    if (!root) return false;
    const cJSON* array = FindTrackArray(root);
    if (!array && cJSON_IsObject(root) &&
        !GetString(root, {"url", "audio_url", "stream_url", "streamUrl", "audio", "src", "play_url"}).empty()) {
        array = nullptr;
        Track track;
        track.title = GetString(root, {"title", "name", "song", "track"});
        track.artist = GetString(root, {"artist", "artist_name", "author", "singer"});
        track.url = GetString(root, {"audio_url", "stream_url", "streamUrl", "audio", "url", "src", "play_url"});
        track.license = GetString(root, {"license_ccurl", "license_url", "license"});
        if (track.title.empty()) track.title = "Audio stream";
        if (track.artist.empty()) track.artist = "Custom API";
        tracks.push_back(std::move(track));
        cJSON_Delete(root);
        return true;
    }
    if (array) {
        cJSON* item = nullptr;
        cJSON_ArrayForEach(item, array) {
            if (tracks.size() >= kMaxTracks) break;
            Track track;
            track.title = GetString(item, {"title", "name", "song", "track"});
            track.artist = GetString(item, {"artist", "artist_name", "author", "singer", "creator"});
            track.url = GetString(item, {"audio_url", "stream_url", "streamUrl", "audio", "url", "src", "play_url", "file"});
            track.license = GetString(item, {"license_ccurl", "license_url", "license"});
            if (track.url.empty()) continue;
            if (track.title.empty()) track.title = "Bài hát " + std::to_string(tracks.size() + 1);
            if (track.artist.empty()) track.artist = "Không rõ nghệ sĩ";
            tracks.push_back(std::move(track));
        }
    }
    cJSON_Delete(root);
    return !tracks.empty();
}

class MusicManager {
public:
    static MusicManager& Instance() {
        static MusicManager instance;
        return instance;
    }

    void Initialize() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (initialized_) return;
        audio_ = &Application::GetInstance().GetAudioService();
        const esp_audio_err_t decoder_result = esp_mp3_dec_register();
        if (decoder_result != ESP_AUDIO_ERR_OK) {
            api_state_ = "ERROR";
            error_ = "Không đăng ký được bộ giải mã MP3.";
            ESP_LOGE(TAG, "MP3 decoder registration failed: %d", decoder_result);
            initialized_ = true;
            return;
        }
        if (xTaskCreate(TaskEntry, "music_player", 8192, this, 4, &task_) != pdPASS) {
            api_state_ = "ERROR";
            error_ = "Không tạo được Music task.";
        }
        initialized_ = true;
    }

    bool GetConfig(ConfigView& config) {
        Settings settings("music", false);
        config.api_url = settings.GetString("api_url");
        config.provider = settings.GetString("provider");
        if (config.provider != "internet_archive" &&
            config.provider != "jamendo" && config.provider != "custom") {
            config.provider = config.api_url.empty() ? "internet_archive" :
                (config.api_url.find("api.jamendo.com") != std::string::npos ? "jamendo" : "custom");
        }
        config.search_url = settings.GetString("search_url");
        config.auth_header = settings.GetString("auth_header", "Authorization");
        config.auth_prefix = settings.GetString("auth_prefix", "Bearer ");
        std::string stored_key = settings.GetString("api_key");
        config.api_key_configured = !stored_key.empty();
        std::fill(stored_key.begin(), stored_key.end(), '\0');
        return true;
    }

    bool SetProvider(const std::string& provider, std::string& error) {
        if (provider != "internet_archive" && provider != "jamendo" && provider != "custom") {
            error = "Nguồn nhạc không được hỗ trợ.";
            return false;
        }
        Settings settings("music", true);
        settings.SetString("provider", provider);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            api_state_ = "UNVERIFIED";
            error_.clear();
        }
        return true;
    }

    bool Configure(const std::string& api_url, const std::string& search_url,
                   const std::string& api_key, const std::string& auth_header,
                   const std::string& auth_prefix, bool clear_api_key, std::string& error) {
        if (!IsValidHttpsSyntax(api_url, error)) return false;
        if (!search_url.empty() && !IsValidHttpsSyntax(search_url, error)) return false;
        if (api_url.size() > 768 || search_url.size() > 768 ||
            api_key.size() > 512 || auth_header.size() > 64 || auth_prefix.size() > 32 ||
            api_key.find_first_of("\r\n") != std::string::npos ||
            auth_prefix.find_first_of("\r\n") != std::string::npos) {
            error = "Một trường cấu hình vượt quá giới hạn hoặc chứa ký tự điều khiển.";
            return false;
        }
        const std::string header = auth_header.empty() ? "Authorization" : auth_header;
        if (!header.empty() && !std::all_of(header.begin(), header.end(), [](unsigned char ch) {
                return std::isalnum(ch) || ch == '-' || ch == '_';
            })) {
            error = "Tên HTTP header xác thực không hợp lệ.";
            return false;
        }
        Settings settings("music", true);
        settings.SetString("api_url", api_url);
        settings.SetString("search_url", search_url);
        settings.SetString("auth_header", auth_header);
        settings.SetString("auth_prefix", auth_prefix);
        if (clear_api_key) settings.SetString("api_key", "");
        else if (!api_key.empty()) settings.SetString("api_key", api_key);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            api_state_ = "UNVERIFIED";
            error_.clear();
        }
        return true;
    }

    bool Test(std::string& api_state, std::string& error) {
        ConfigView config;
        GetConfig(config);
        if (config.provider == "internet_archive") return TestInternetArchive(api_state, error);
        if (config.api_url.empty()) {
            error = "Chưa cấu hình API URL.";
            api_state = "NEEDS_CONFIG";
            return false;
        }
        std::string key, header, prefix;
        LoadCredentials(key, header, prefix);
        std::string test_url = config.search_url.empty() ? config.api_url : config.search_url;
        if (!config.search_url.empty()) {
            const size_t placeholder = test_url.find("{query}");
            if (placeholder != std::string::npos) test_url.replace(placeholder, 7, "music");
            else test_url += (test_url.find('?') == std::string::npos ? "?q=music" : "&q=music");
        }
        HttpContext context;
        context.max_body = kMaxTestResponse;
        context.collect_body = true;
        int status = 0;
        const esp_err_t result = HttpGet(test_url, key, header, prefix, context, false, status);
        std::fill(key.begin(), key.end(), '\0');

        if ((status == 200 || status == 206) &&
            (context.content_type.find("audio/mpeg") != std::string::npos ||
             context.content_type.find("audio/mp3") != std::string::npos ||
             context.content_type.find("application/octet-stream") != std::string::npos) &&
            !context.body.empty()) {
            Track direct{"Audio stream", "Custom API", test_url};
            {
                std::lock_guard<std::mutex> lock(mutex_);
                tracks_.assign(1, std::move(direct));
                current_index_ = 0;
                api_state_ = "PLAYABLE";
                error_.clear();
            }
            api_state = "PLAYABLE";
            return true;
        }

        if ((result == ESP_OK || context.truncated) && status == 200 && !context.body.empty()) {
            std::vector<Track> found;
            if (ParseTracks(context.body, found)) {
                ParsedUrl stream_url, api_url;
                std::string stream_error;
                if (!ParseAndResolveUrl(found.front().url, stream_url, stream_error, true)) {
                    api_state = "NEEDS_CONFIG";
                    error = "API trả về bài hát nhưng URL luồng không hợp lệ: " + stream_error;
                    SetApiState(api_state, error);
                    return false;
                }
                std::string stream_key, stream_header, stream_prefix;
                LoadCredentials(stream_key, stream_header, stream_prefix);
                const bool same_host = ParseAndResolveUrl(config.api_url, api_url, stream_error) &&
                                       stream_url.host == api_url.host;
                if (!same_host) {
                    std::fill(stream_key.begin(), stream_key.end(), '\0');
                    stream_key.clear();
                    stream_header.clear();
                    stream_prefix.clear();
                }
                HttpContext stream_context;
                stream_context.max_body = kMaxTestResponse;
                int stream_status = 0;
                (void)HttpGet(found.front().url, stream_key,
                    stream_header, stream_prefix, stream_context, true, stream_status, true);
                std::fill(stream_key.begin(), stream_key.end(), '\0');
                const bool audio_response = (stream_status == 200 || stream_status == 206) &&
                    !stream_context.body.empty() &&
                    (stream_context.content_type.find("audio/mpeg") != std::string::npos ||
                     stream_context.content_type.find("audio/mp3") != std::string::npos ||
                     stream_context.content_type.find("application/octet-stream") != std::string::npos);
                if (!audio_response) {
                    api_state = "NEEDS_CONFIG";
                    error = "API trả về danh sách bài hát nhưng URL stream chưa xác nhận được MP3/audio.";
                    SetApiState(api_state, error);
                    return false;
                }
                std::lock_guard<std::mutex> lock(mutex_);
                tracks_ = std::move(found);
                current_index_ = 0;
                api_state_ = "PLAYABLE";
                error_.clear();
                api_state = "PLAYABLE";
                return true;
            }
            if (IsEmptyTrackList(context.body)) {
                api_state = "UNVERIFIED";
                error = "API đã phản hồi nhưng chưa có bài hát để xác minh luồng âm thanh.";
                SetApiState(api_state, error);
                return true;
            }
            api_state = IsValidJsonDocument(context.body) ? "NEEDS_CONFIG" : "UNSUPPORTED";
            error = api_state == "NEEDS_CONFIG"
                ? "API đã phản hồi nhưng chưa nhận diện được danh sách bài hát. Cần cấu hình JSON schema hoặc Search URL phù hợp."
                : "API đã kết nối nhưng phản hồi không phải JSON/MP3 được hỗ trợ.";
            SetApiState(api_state, error);
            return false;
        }

        api_state = context.error.find("API URL cần API Key") != std::string::npos ||
                    status == 401 || status == 403 || status == 404
            ? "NEEDS_CONFIG"
            : (status >= 400 && status < 500 && status != 429 ? "UNSUPPORTED" : "UNVERIFIED");
        error = !context.error.empty() ? context.error :
                status ? "API trả về HTTP " + std::to_string(status) :
                "Không kết nối được API qua HTTPS.";
        if (result != ESP_OK && error.empty()) error = esp_err_to_name(result);
        SetApiState(api_state, error);
        return false;
    }

    bool Search(const std::string& query, std::vector<TrackView>& views, std::string& error) {
        if (query.empty() || query.size() > 160) {
            error = "Nhập từ khóa tìm kiếm từ 1 đến 160 ký tự.";
            return false;
        }
        ConfigView config;
        GetConfig(config);
        if (config.provider == "internet_archive") {
            std::vector<Track> found;
            if (!SearchInternetArchive(query, found, error)) {
                SetApiState("UNVERIFIED", error);
                return false;
            }
            views.clear();
            for (const auto& track : found) views.push_back({track.title, track.artist, track.license});
            {
                std::lock_guard<std::mutex> lock(mutex_);
                tracks_ = std::move(found);
                current_index_ = 0;
                api_state_ = "UNVERIFIED";
                error_ = tracks_.empty()
                    ? "Không tìm thấy file MP3 có giấy phép CC0 hoặc CC BY."
                    : "Đã tìm thấy nội dung; phát thử để xác nhận bộ giải mã MP3.";
            }
            return true;
        }
        if (config.api_url.empty()) {
            error = "Chưa cấu hình API URL.";
            return false;
        }
        std::string endpoint = config.search_url.empty() ? config.api_url : config.search_url;
        const std::string encoded = PercentEncode(query);
        const size_t placeholder = endpoint.find("{query}");
        if (placeholder != std::string::npos) endpoint.replace(placeholder, 7, encoded);
        else endpoint += (endpoint.find('?') == std::string::npos ? "?q=" : "&q=") + encoded;

        std::string key, header, prefix;
        LoadCredentials(key, header, prefix);
        HttpContext context;
        context.max_body = kMaxApiResponse;
        int status = 0;
        const esp_err_t result = HttpGet(endpoint, key, header, prefix, context, false, status);
        std::fill(key.begin(), key.end(), '\0');
        if (result != ESP_OK || status != 200 || context.oversized) {
            error = context.error.empty()
                ? (context.oversized ? "API trả về dữ liệu quá lớn." :
                   "Không tìm kiếm được bài hát (HTTP " + std::to_string(status) + ").")
                : context.error;
            const std::string state = context.error.find("API URL cần API Key") != std::string::npos ||
                status == 401 || status == 403 || status == 404
                ? "NEEDS_CONFIG"
                : (status >= 400 && status < 500 && status != 429 ? "UNSUPPORTED" : "UNVERIFIED");
            SetApiState(state, error);
            return false;
        }
        std::vector<Track> found;
        if (!ParseTracks(context.body, found)) {
            if (IsEmptyTrackList(context.body)) {
                views.clear();
                std::lock_guard<std::mutex> lock(mutex_);
                tracks_.clear();
                current_index_ = 0;
                api_state_ = "UNVERIFIED";
                error_ = "Chưa có kết quả để xác minh URL stream.";
                return true;
            }
            error = "API đã phản hồi nhưng JSON không có danh sách bài hát hoặc trường audio_url.";
            SetApiState(IsValidJsonDocument(context.body) ? "NEEDS_CONFIG" : "UNSUPPORTED", error);
            return false;
        }
        views.clear();
        for (const auto& track : found) views.push_back({track.title, track.artist, track.license});
        {
            std::lock_guard<std::mutex> lock(mutex_);
            tracks_ = std::move(found);
            current_index_ = 0;
            api_state_ = "UNVERIFIED";
            error_ = "Đã tìm thấy bài hát; cần giải mã thành công luồng MP3 để xác nhận PLAYABLE.";
        }
        return true;
    }

    bool Play(size_t index, std::string& error) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_ || task_ == nullptr) {
            error = error_.empty() ? "Music Core chưa sẵn sàng." : error_;
            return false;
        }
        if (index >= tracks_.size()) {
            error = "Không tìm thấy bài hát trong danh sách phát.";
            return false;
        }
        current_index_ = index;
        paused_ = false;
        generation_++;
        state_ = "connecting";
        error_.clear();
        cv_.notify_all();
        return true;
    }

    bool Pause(std::string& error) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != "playing" && state_ != "connecting" && state_ != "waiting_ai") {
            error = "Hiện không có bài hát đang phát.";
            return false;
        }
        paused_ = true;
        state_ = "paused";
        return true;
    }

    bool Resume(std::string& error) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != "paused" && state_ != "waiting_ai") {
            error = "Music hiện không ở trạng thái tạm dừng.";
            return false;
        }
        paused_ = false;
        state_ = "playing";
        cv_.notify_all();
        return true;
    }

    bool Stop(std::string&) {
        std::lock_guard<std::mutex> lock(mutex_);
        generation_++;
        paused_ = false;
        state_ = "stopped";
        error_.clear();
        cv_.notify_all();
        return true;
    }

    bool Next(std::string& error) { return SelectRelative(1, error); }
    bool Previous(std::string& error) { return SelectRelative(-1, error); }

    bool SetMode(const std::string& mode, std::string& error) {
        if (mode != "sequence" && mode != "shuffle" && mode != "repeat") {
            error = "Chế độ phát không hợp lệ.";
            return false;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        mode_ = mode;
        return true;
    }

    void GetStatus(StatusView& status) {
        std::lock_guard<std::mutex> lock(mutex_);
        status.api_state = api_state_;
        status.state = state_;
        status.mode = mode_;
        status.error = error_;
        status.queue_size = tracks_.size();
        status.current_index = current_index_;
        if (current_index_ < tracks_.size()) {
            status.title = tracks_[current_index_].title;
            status.artist = tracks_[current_index_].artist;
        }
    }

private:
    MusicManager() = default;

    static void TaskEntry(void* arg) {
        static_cast<MusicManager*>(arg)->Worker();
    }

    void Worker() {
        uint32_t seen_generation = 0;
        for (;;) {
            Track track;
            uint32_t generation = 0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this, seen_generation]() { return generation_ != seen_generation; });
                generation = generation_;
                seen_generation = generation;
                if (state_ == "stopped" || tracks_.empty() || current_index_ >= tracks_.size()) continue;
                track = tracks_[current_index_];
                state_ = "connecting";
            }

            std::string error;
            const bool completed = PlayUrl(track, generation, error);
            bool start_next = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (generation != generation_) continue;
                if (!completed) {
                    state_ = "error";
                    error_ = error.empty() ? "Luồng nhạc bị ngắt hoặc định dạng không hỗ trợ." : error;
                } else {
                    error_.clear();
                    if (mode_ == "repeat") {
                        current_index_ = (current_index_ + 1) % tracks_.size();
                        start_next = true;
                    } else if (mode_ == "shuffle" && tracks_.size() > 1) {
                        const size_t offset = 1 + (esp_random() % (tracks_.size() - 1));
                        current_index_ = (current_index_ + offset) % tracks_.size();
                        start_next = true;
                    } else if (current_index_ + 1 < tracks_.size()) {
                        ++current_index_;
                        start_next = true;
                    } else {
                        state_ = "stopped";
                    }
                }
                if (start_next) {
                    generation_++;
                    state_ = "connecting";
                    cv_.notify_all();
                }
            }
        }
    }

    bool SelectRelative(int direction, std::string& error) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (tracks_.empty()) {
            error = "Danh sách phát đang trống.";
            return false;
        }
        if (direction > 0 && mode_ == "shuffle" && tracks_.size() > 1) {
            const size_t offset = 1 + (esp_random() % (tracks_.size() - 1));
            current_index_ = (current_index_ + offset) % tracks_.size();
        } else if (direction > 0) {
            if (current_index_ + 1 >= tracks_.size()) {
                if (mode_ == "repeat") current_index_ = 0;
                else {
                    error = "Đã đến bài cuối trong danh sách.";
                    return false;
                }
            } else ++current_index_;
        } else {
            if (current_index_ == 0) {
                if (mode_ == "repeat") current_index_ = tracks_.size() - 1;
                else {
                    error = "Đã ở bài đầu tiên trong danh sách.";
                    return false;
                }
            } else --current_index_;
        }
        generation_++;
        paused_ = false;
        state_ = "connecting";
        error_.clear();
        cv_.notify_all();
        return true;
    }


    bool FetchArchiveItemTrack(const std::string& identifier,
                               const std::string& search_title,
                               const std::string& search_artist,
                               const std::string& search_license,
                               Track& track) {
        if (!IsArchiveIdentifier(identifier)) return false;
        HttpContext context;
        context.max_body = kMaxApiResponse;
        int status = 0;
        const std::string metadata_url = "https://archive.org/metadata/" + PercentEncode(identifier);
        const esp_err_t result = HttpGet(metadata_url, "", "", "", context, false, status);
        if (result != ESP_OK || status != 200 || context.oversized) return false;
        cJSON* root = cJSON_ParseWithLength(context.body.data(), context.body.size());
        if (!root) return false;
        const cJSON* metadata = cJSON_GetObjectItemCaseSensitive(root, "metadata");
        const std::string license = GetFirstString(metadata, "licenseurl");
        const std::string server = GetString(root, {"d1"});
        const std::string directory = GetString(root, {"dir"});
        if (!IsAllowedArchiveLicense(license) || server.empty() || server.size() > 253 ||
            directory.empty() || directory[0] != '/' || directory.find("..") != std::string::npos ||
            directory.find_first_of("\\\\?#") != std::string::npos ||
            std::any_of(directory.begin(), directory.end(), [](unsigned char ch) { return ch <= 0x20 || ch == 0x7f; })) {
            cJSON_Delete(root);
            return false;
        }
        std::string lower_server = server;
        std::transform(lower_server.begin(), lower_server.end(), lower_server.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        const std::string archive_suffix = ".archive.org";
        if (lower_server.size() <= archive_suffix.size() ||
            lower_server.compare(lower_server.size() - archive_suffix.size(),
                                 archive_suffix.size(), archive_suffix) != 0 ||
            lower_server.find_first_of("/\\\\:@") != std::string::npos) {
            cJSON_Delete(root);
            return false;
        }
        const cJSON* files = cJSON_GetObjectItemCaseSensitive(root, "files");
        if (!cJSON_IsArray(files)) {
            cJSON_Delete(root);
            return false;
        }
        const cJSON* file = nullptr;
        cJSON_ArrayForEach(file, files) {
            const std::string name = GetString(file, {"name"});
            const std::string format = GetString(file, {"format"});
            if (name.empty() || name.size() > 240 || name.find_first_of("/\\\\?#") != std::string::npos ||
                name.find("..") != std::string::npos || !IsArchiveMp3(name, format)) continue;
            track.title = search_title.empty() ? GetFirstString(metadata, "title") : search_title;
            track.artist = search_artist.empty() ? GetFirstString(metadata, "creator") : search_artist;
            track.license = license.empty() ? search_license : license;
            track.url = "https://" + server + directory + "/" + PercentEncode(name);
            if (track.title.empty()) track.title = "Internet Archive audio";
            if (track.artist.empty()) track.artist = "Internet Archive";
            cJSON_Delete(root);
            return true;
        }
        cJSON_Delete(root);
        return false;
    }

    bool SearchInternetArchive(const std::string& query, std::vector<Track>& found, std::string& error) {
        const std::string phrase = EscapeLucenePhrase(query);
        const std::string lucene =
            "mediatype:audio AND (licenseurl:http*creativecommons.org/licenses/by/* OR "
            "licenseurl:http*creativecommons.org/publicdomain/zero/1.0*) AND "
            "(title:\\"" + phrase + "\\" OR creator:\\"" + phrase + "\\")";
        const std::string endpoint =
            "https://archive.org/advancedsearch.php?q=" + PercentEncode(lucene) +
            "&fl%5B%5D=identifier&fl%5B%5D=title&fl%5B%5D=creator&fl%5B%5D=licenseurl"
            "&rows=8&page=1&output=json";
        HttpContext context;
        context.max_body = kMaxApiResponse;
        int status = 0;
        const esp_err_t result = HttpGet(endpoint, "", "", "", context, false, status);
        if (result != ESP_OK || status != 200 || context.oversized) {
            error = context.error.empty()
                ? (status ? "Internet Archive trả về HTTP " + std::to_string(status) :
                   "Không kết nối được Internet Archive qua HTTPS.")
                : context.error;
            return false;
        }
        cJSON* root = cJSON_ParseWithLength(context.body.data(), context.body.size());
        const cJSON* response = root ? cJSON_GetObjectItemCaseSensitive(root, "response") : nullptr;
        const cJSON* docs = response ? cJSON_GetObjectItemCaseSensitive(response, "docs") : nullptr;
        if (!cJSON_IsArray(docs)) {
            if (root) cJSON_Delete(root);
            error = "Internet Archive trả về JSON không có danh sách kết quả hợp lệ.";
            return false;
        }
        found.clear();
        size_t inspected = 0;
        const cJSON* item = nullptr;
        cJSON_ArrayForEach(item, docs) {
            if (found.size() >= 8 || inspected >= 5) break;
            const std::string identifier = GetString(item, {"identifier"});
            const std::string title = GetFirstString(item, "title");
            const std::string artist = GetFirstString(item, "creator");
            const std::string license = GetFirstString(item, "licenseurl");
            if (!IsArchiveIdentifier(identifier) || !IsAllowedArchiveLicense(license)) continue;
            ++inspected;
            Track track;
            if (FetchArchiveItemTrack(identifier, title, artist, license, track)) found.push_back(std::move(track));
        }
        cJSON_Delete(root);
        return true;
    }

    bool TestInternetArchive(std::string& api_state, std::string& error) {
        std::vector<Track> found;
        if (!SearchInternetArchive("music", found, error)) {
            api_state = "UNVERIFIED";
            SetApiState(api_state, error);
            return false;
        }
        if (found.empty()) {
            api_state = "UNVERIFIED";
            error = "Đã kết nối Internet Archive nhưng chưa tìm thấy file MP3 phù hợp để thử.";
            SetApiState(api_state, error);
            return true;
        }
        HttpContext stream_context;
        stream_context.max_body = kMaxTestResponse;
        int stream_status = 0;
        const esp_err_t stream_result = HttpGet(found.front().url, "", "", "", stream_context, true, stream_status, true);
        const bool audio_response = (stream_result == ESP_OK || stream_context.truncated) &&
            (stream_status == 200 || stream_status == 206) && !stream_context.body.empty() &&
            (stream_context.content_type.find("audio/mpeg") != std::string::npos ||
             stream_context.content_type.find("audio/mp3") != std::string::npos ||
             stream_context.content_type.find("application/octet-stream") != std::string::npos);
        if (!audio_response) {
            api_state = "UNVERIFIED";
            error = stream_context.error.empty()
                ? "Đã tìm thấy nội dung nhưng chưa xác nhận được luồng MP3 qua HTTPS."
                : stream_context.error;
            SetApiState(api_state, error);
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            tracks_ = std::move(found);
            current_index_ = 0;
            api_state_ = "UNVERIFIED";
            error_ = "Nguồn đã phản hồi; phát thử để xác nhận bộ giải mã MP3.";
        }
        api_state = "UNVERIFIED";
        error = "Kết nối Internet Archive và tìm thấy luồng MP3 mẫu.";
        return true;
    }

    void LoadCredentials(std::string& key, std::string& header, std::string& prefix) {
        Settings settings("music", false);
        key = settings.GetString("api_key");
        header = settings.GetString("auth_header", "Authorization");
        prefix = settings.GetString("auth_prefix", "Bearer ");
    }

    esp_err_t HttpGet(const std::string& url, const std::string& key,
                      const std::string& auth_header, const std::string& auth_prefix,
                      HttpContext& context, bool range_test, int& status,
                      bool allow_signed_query = false) {
        ParsedUrl parsed;
        if (!ParseAndResolveUrl(url, parsed, context.error, allow_signed_query)) return ESP_FAIL;

        if (parsed.query.find("{api_key}") != std::string::npos) {
            if (key.empty()) {
                context.error = "API URL cần API Key/Client ID nhưng chưa được cấu hình.";
                return ESP_ERR_INVALID_ARG;
            }
            std::string encoded_key = PercentEncode(key);
            size_t at = 0;
            while ((at = parsed.query.find("{api_key}", at)) != std::string::npos) {
                parsed.query.replace(at, 9, encoded_key);
                at += encoded_key.size();
            }
            std::fill(encoded_key.begin(), encoded_key.end(), '\0');
        }
        esp_http_client_config_t config{};
        config.host = parsed.ip.c_str();
        config.port = 443;
        config.path = parsed.path.c_str();
        config.query = parsed.query.empty() ? nullptr : parsed.query.c_str();
        config.transport_type = HTTP_TRANSPORT_OVER_SSL;
        config.common_name = parsed.host.c_str();
        config.crt_bundle_attach = esp_crt_bundle_attach;
        config.disable_auto_redirect = true;
        config.timeout_ms = kHttpTimeoutMs;
        config.buffer_size = 2048;
        config.event_handler = HttpEvent;
        config.user_data = &context;
        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) {
            context.error = "Không khởi tạo được HTTPS client.";
            std::fill(parsed.query.begin(), parsed.query.end(), '\0');
            return ESP_FAIL;
        }
        std::string auth_value;
        esp_http_client_set_header(client, "Host", parsed.host.c_str());
        if (!key.empty() && !auth_header.empty()) {
            auth_value = auth_prefix + key;
            esp_http_client_set_header(client, auth_header.c_str(), auth_value.c_str());
        }
        if (range_test) esp_http_client_set_header(client, "Range", "bytes=0-8191");
        const esp_err_t result = esp_http_client_perform(client);
        status = esp_http_client_get_status_code(client);
        esp_http_client_cleanup(client);
        std::fill(auth_value.begin(), auth_value.end(), '\0');
        std::fill(parsed.query.begin(), parsed.query.end(), '\0');
        return result;
    }

    static esp_err_t HttpEvent(esp_http_client_event_t* event) {
        if (!event || !event->user_data) return ESP_FAIL;
        auto* context = static_cast<HttpContext*>(event->user_data);
        if (event->event_id == HTTP_EVENT_ON_HEADER && event->header_key && event->header_value) {
            std::string key = event->header_key;
            std::transform(key.begin(), key.end(), key.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (key == "content-type") context->content_type = event->header_value;
        }
        if (event->event_id != HTTP_EVENT_ON_DATA || !event->data || event->data_len <= 0) return ESP_OK;

        const size_t length = static_cast<size_t>(event->data_len);
        if (context->collect_body) {
            if (context->body.size() + length > context->max_body) {
                const size_t remaining = context->max_body > context->body.size()
                    ? context->max_body - context->body.size() : 0;
                if (remaining) context->body.append(static_cast<const char*>(event->data), remaining);
                context->oversized = true;
                context->truncated = true;
                return ESP_FAIL;
            }
            context->body.append(static_cast<const char*>(event->data), length);
            if (context->max_body == kMaxTestResponse && context->body.size() >= kMaxTestResponse) {
                context->truncated = true;
                return ESP_FAIL;
            }
            return ESP_OK;
        }

        if (context->manager == nullptr) return ESP_FAIL;
        return context->manager->DecodeAndQueue(*context,
            static_cast<const uint8_t*>(event->data), length) ? ESP_OK : ESP_FAIL;
    }

    bool WaitForAudioSlot(uint32_t generation) {
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (generation != generation_) return false;
                if (paused_) {
                    state_ = "paused";
                } else {
                    const GeminiRuntimeStatus gemini = WebAdminServer::GetGeminiRuntimeStatus();
                    const bool gemini_busy = gemini.phase == "listening" ||
                        gemini.phase == "thinking" || gemini.phase == "speaking";
                    if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle ||
                        gemini_busy || (audio_ && !audio_->IsPlaybackIdle())) {
                        state_ = "waiting_ai";
                    } else {
                        state_ = "playing";
                        return true;
                    }
                }
            }
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }

    bool DecodeAndQueue(HttpContext& context, const uint8_t* data, size_t length) {
        if (context.content_type.size() &&
            context.content_type.find("audio/") == std::string::npos &&
            context.content_type.find("octet-stream") == std::string::npos) {
            context.error = "Nguồn phát không trả về dữ liệu âm thanh.";
            return false;
        }
        if (!context.decoder) {
            esp_audio_simple_dec_cfg_t config{};
            config.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
            config.use_frame_dec = false;
            const esp_audio_err_t result = esp_audio_simple_dec_open(&config, &context.decoder);
            if (result != ESP_AUDIO_ERR_OK || !context.decoder) {
                context.error = "Không mở được bộ giải mã MP3.";
                return false;
            }
            context.pcm_buffer.resize(8192);
        }

        esp_audio_simple_dec_raw_t raw{};
        raw.buffer = const_cast<uint8_t*>(data);
        raw.len = static_cast<uint32_t>(length);
        raw.eos = false;
        raw.frame_recover = ESP_AUDIO_SIMPLE_DEC_RECOVERY_NONE;

        while (raw.len > 0) {
            esp_audio_simple_dec_out_t frame{};
            frame.buffer = context.pcm_buffer.data();
            frame.len = static_cast<uint32_t>(context.pcm_buffer.size());
            const esp_audio_err_t result = esp_audio_simple_dec_process(context.decoder, &raw, &frame);
            if (result == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
                if (frame.needed_size == 0 || frame.needed_size > 32768) {
                    context.error = "Khung MP3 vượt giới hạn bộ nhớ giải mã.";
                    return false;
                }
                context.pcm_buffer.resize(frame.needed_size);
                continue;
            }
            if (result != ESP_AUDIO_ERR_OK) {
                context.error = "Dữ liệu không phải MP3 hợp lệ hoặc decoder từ chối stream.";
                return false;
            }
            if (frame.decoded_size > 0 && !ConvertAndQueue(context, frame.decoded_size)) return false;
            if (raw.consumed == 0 && frame.decoded_size == 0) break;
            if (raw.consumed > raw.len) {
                context.error = "MP3 decoder trả về số byte đã tiêu thụ không hợp lệ.";
                return false;
            }
            raw.buffer += raw.consumed;
            raw.len -= raw.consumed;
        }
        return true;
    }

    bool ConvertAndQueue(HttpContext& context, size_t decoded_bytes) {
        if ((decoded_bytes % sizeof(int16_t)) != 0) {
            context.error = "PCM từ MP3 decoder không căn chỉnh 16-bit.";
            return false;
        }
        if (!context.decoder_info_ready) {
            if (esp_audio_simple_dec_get_info(context.decoder, &context.decoder_info) != ESP_AUDIO_ERR_OK) {
                context.error = "Không đọc được sample rate/channel của MP3.";
                return false;
            }
            if (context.decoder_info.bits_per_sample != 16 ||
                (context.decoder_info.channel != 1 && context.decoder_info.channel != 2) ||
                context.decoder_info.sample_rate < 8000 || context.decoder_info.sample_rate > 48000) {
                context.error = "MP3 chỉ hỗ trợ PCM 16-bit mono/stereo, sample rate 8–48 kHz.";
                return false;
            }
            context.decoder_info_ready = true;
        }

        const auto* samples = reinterpret_cast<const int16_t*>(context.pcm_buffer.data());
        const size_t count = decoded_bytes / sizeof(int16_t);
        std::vector<int16_t> mono;
        if (context.decoder_info.channel == 2) {
            mono.resize(count / 2);
            for (size_t i = 0; i + 1 < count; i += 2) {
                mono[i / 2] = static_cast<int16_t>(
                    (static_cast<int32_t>(samples[i]) + static_cast<int32_t>(samples[i + 1])) / 2);
            }
        } else {
            mono.assign(samples, samples + count);
        }

        if (context.decoder_info.sample_rate != kOutputRate && !context.resampler) {
            esp_ae_rate_cvt_cfg_t cfg{};
            cfg.src_rate = context.decoder_info.sample_rate;
            cfg.dest_rate = kOutputRate;
            cfg.channel = 1;
            cfg.bits_per_sample = ESP_AUDIO_BIT16;
            cfg.complexity = 2;
            cfg.perf_type = ESP_AE_RATE_CVT_PERF_TYPE_SPEED;
            if (esp_ae_rate_cvt_open(&cfg, &context.resampler) != ESP_OK || !context.resampler) {
                context.error = "Không khởi tạo được bộ chuyển sample rate MP3.";
                return false;
            }
        }

        if (context.resampler) {
            uint32_t max_samples = 0;
            if (esp_ae_rate_cvt_get_max_out_sample_num(context.resampler, mono.size(), &max_samples) != ESP_OK ||
                max_samples == 0 || max_samples > 65536) {
                context.error = "Không tính được kích thước PCM sau resample.";
                return false;
            }
            std::vector<int16_t> converted(max_samples);
            uint32_t actual = max_samples;
            if (esp_ae_rate_cvt_process(context.resampler,
                    reinterpret_cast<esp_ae_sample_t*>(mono.data()), mono.size(),
                    reinterpret_cast<esp_ae_sample_t*>(converted.data()), &actual) != ESP_OK) {
                context.error = "Không chuyển được PCM sang 24 kHz.";
                return false;
            }
            converted.resize(actual);
            mono = std::move(converted);
        }

        if (mono.empty()) return true;
        if (!WaitForAudioSlot(context.generation)) return false;
        const auto* pcm_bytes = reinterpret_cast<const uint8_t*>(mono.data());
        const size_t pcm_size = mono.size() * sizeof(mono[0]);
        while (!audio_->PushPcmPlayback(pcm_bytes, pcm_size)) {
            if (!WaitForAudioSlot(context.generation)) return false;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        return true;
    }

    bool PlayUrl(const Track& track, uint32_t generation, std::string& error) {
        HttpContext context;
        context.collect_body = false;
        context.manager = this;
        context.generation = generation;
        std::string key, header, prefix;
        LoadCredentials(key, header, prefix);
        int status = 0;
        ConfigView config;
        GetConfig(config);
        ParsedUrl stream_url, api_url;
        std::string host_check_error;
        const bool same_api_host = ParseAndResolveUrl(track.url, stream_url, host_check_error, true) &&
            ParseAndResolveUrl(config.api_url, api_url, host_check_error) &&
            stream_url.host == api_url.host;
        if (!same_api_host) {
            std::fill(key.begin(), key.end(), '\0');
            key.clear();
            header.clear();
            prefix.clear();
        }
        const esp_err_t result = HttpGet(track.url, key, header, prefix, context, false, status, true);
        std::fill(key.begin(), key.end(), '\0');
        if (context.decoder) esp_audio_simple_dec_close(context.decoder);
        if (context.resampler) esp_ae_rate_cvt_close(context.resampler);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (generation != generation_) return false;
        }
        if (result != ESP_OK || (status != 200 && status != 206)) {
            error = context.error.empty()
                ? "Không tải được luồng nhạc qua HTTPS (HTTP " + std::to_string(status) + ")."
                : context.error;
            const std::string state = (status == 401 || status == 403 || status == 404)
                ? "NEEDS_CONFIG"
                : (status >= 400 && status < 500 && status != 429 ? "UNSUPPORTED" : "UNVERIFIED");
            SetApiState(state, error);
            return false;
        }
        if (!context.error.empty()) {
            error = context.error;
            SetApiState("UNSUPPORTED", error);
            return false;
        }
        if (!context.decoder_info_ready) {
            error = "API không trả về khung MP3 có thể giải mã.";
            SetApiState("UNSUPPORTED", error);
            return false;
        }
        SetApiState("PLAYABLE", "");
        return true;
    }

    void SetApiState(const std::string& state, const std::string& error) {
        std::lock_guard<std::mutex> lock(mutex_);
        api_state_ = state;
        error_ = error;
    }

    AudioService* audio_ = nullptr;
    TaskHandle_t task_ = nullptr;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<Track> tracks_;
    size_t current_index_ = 0;
    uint32_t generation_ = 0;
    bool initialized_ = false;
    bool paused_ = false;
    std::string api_state_ = "UNVERIFIED";
    std::string state_ = "stopped";
    std::string mode_ = "sequence";
    std::string error_;
};

} // namespace

void Initialize() { MusicManager::Instance().Initialize(); }
bool GetConfig(ConfigView& config) { return MusicManager::Instance().GetConfig(config); }
bool SetProvider(const std::string& provider, std::string& error) {
    return MusicManager::Instance().SetProvider(provider, error);
}
bool Configure(const std::string& api_url, const std::string& search_url,
               const std::string& api_key, const std::string& auth_header,
               const std::string& auth_prefix, bool clear_api_key, std::string& error) {
    return MusicManager::Instance().Configure(api_url, search_url, api_key, auth_header,
                                              auth_prefix, clear_api_key, error);
}
bool Test(std::string& api_state, std::string& error) {
    return MusicManager::Instance().Test(api_state, error);
}
bool Search(const std::string& query, std::vector<TrackView>& tracks, std::string& error) {
    return MusicManager::Instance().Search(query, tracks, error);
}
bool Play(size_t index, std::string& error) { return MusicManager::Instance().Play(index, error); }
bool Pause(std::string& error) { return MusicManager::Instance().Pause(error); }
bool Resume(std::string& error) { return MusicManager::Instance().Resume(error); }
bool Stop(std::string& error) { return MusicManager::Instance().Stop(error); }
bool Next(std::string& error) { return MusicManager::Instance().Next(error); }
bool Previous(std::string& error) { return MusicManager::Instance().Previous(error); }
bool SetMode(const std::string& mode, std::string& error) {
    return MusicManager::Instance().SetMode(mode, error);
}
void GetStatus(StatusView& status) { MusicManager::Instance().GetStatus(status); }

} // namespace chatai::music
