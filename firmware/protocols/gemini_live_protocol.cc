#include "gemini_live_protocol.h"
#include "board.h"
#include "settings.h"
#include "web_admin_server.h"
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#define TAG "GeminiLive"
namespace {
constexpr char kUrl[] = "wss://generativelanguage.googleapis.com/ws/google.ai.generativelanguage.v1beta.GenerativeService.BidiGenerateContent";
constexpr char kApiKeyModel[] = "gemini-3.8-live";
constexpr size_t kMaxMessage = 64 * 1024; // Bounded JSON envelope limit; WebSocket transport ceiling is 256 KiB.
constexpr size_t kBaselineMessageSize = 8192;
constexpr size_t kMaxAudioBase64Bytes = 48 * 1024; // Bound one PCM part within the 64 KiB JSON envelope.
const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string Encode64(const uint8_t* data, size_t size) {
    std::string out;
    out.reserve(4 * ((size + 2) / 3));
    for (size_t i = 0; i < size; i += 3) {
        const uint32_t a = data[i], b = i + 1 < size ? data[i + 1] : 0, c = i + 2 < size ? data[i + 2] : 0;
        const uint32_t v = (a << 16) | (b << 8) | c;
        out.push_back(kB64[(v >> 18) & 63]); out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(i + 1 < size ? kB64[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < size ? kB64[v & 63] : '=');
    }
    return out;
}
const char* TransportFailureStage(NetworkErrc code) {
    switch (code) {
        case NetworkErrc::DnsFailed: return "dns_failed";
        case NetworkErrc::TlsFailed: return "tls_failed";
        case NetworkErrc::ConnectFailed: return "tcp_connect_failed";
        case NetworkErrc::Timeout: return "transport_timeout";
        case NetworkErrc::ProtocolError: return "websocket_handshake_failed";
        case NetworkErrc::AuthRejected: return "authentication_rejected";
        case NetworkErrc::NetworkUnavailable: return "network_unavailable";
        default: return "transport_error";
    }
}
bool Decode64(const char* data, size_t size, std::vector<uint8_t>& out) {
    if (!data || !size || size > kMaxAudioBase64Bytes || size % 4 != 0) return false;
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.clear(); out.reserve((size / 4) * 3);
    for (size_t i = 0; i < size; i += 4) {
        const bool pad2 = data[i + 2] == '=', pad3 = data[i + 3] == '=';
        if ((pad2 && !pad3) || ((pad2 || pad3) && i + 4 != size)) return false;
        const int a = value(data[i]), b = value(data[i + 1]);
        const int c = pad2 ? 0 : value(data[i + 2]), d = pad3 ? 0 : value(data[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return false;
        const uint32_t v = (static_cast<uint32_t>(a) << 18) | (static_cast<uint32_t>(b) << 12) |
                           (static_cast<uint32_t>(c) << 6) | static_cast<uint32_t>(d);
        out.push_back(static_cast<uint8_t>(v >> 16));
        if (!pad2) out.push_back(static_cast<uint8_t>(v >> 8));
        if (!pad3) out.push_back(static_cast<uint8_t>(v));
    }
    return true;
}
std::string UrlEncode(const std::string& value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(value.size() * 3);
    for (unsigned char ch : value) {
        const bool safe = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                          (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
                          ch == '.' || ch == '~';
        if (safe) {
            encoded.push_back(static_cast<char>(ch));
        } else {
            encoded.push_back('%');
            encoded.push_back(kHex[ch >> 4]);
            encoded.push_back(kHex[ch & 0x0f]);
        }
    }
    return encoded;
}
std::string PrintJson(cJSON* root) {
    char* p = cJSON_PrintUnformatted(root); if (!p) return {};
    std::string s(p); cJSON_free(p); return s;
}
}
GeminiLiveProtocol::GeminiLiveProtocol(AudioService& audio) : audio_service_(audio) {
    event_group_ = xEventGroupCreate();
    if (event_group_) ecc_work_queue_ = xQueueCreate(2, sizeof(EccWorkItem*));
    if (ecc_work_queue_ && xTaskCreate(&GeminiLiveProtocol::EccWorkerTask, "ecc_worker", 8192,
                                       this, 4, &ecc_worker_task_) != pdPASS) {
        vQueueDelete(ecc_work_queue_);
        ecc_work_queue_ = nullptr;
        ecc_worker_task_ = nullptr;
    }
}
GeminiLiveProtocol::~GeminiLiveProtocol() {
    CloseAudioChannel(false);
    if (ecc_worker_task_ && ecc_work_queue_) {
        EccWorkItem* stop = nullptr;
        xQueueSend(ecc_work_queue_, &stop, portMAX_DELAY);
        xEventGroupWaitBits(event_group_, kEccWorkerStopped, pdTRUE, pdTRUE, portMAX_DELAY);
    }
    if (ecc_work_queue_) vQueueDelete(ecc_work_queue_);
    if (event_group_) vEventGroupDelete(event_group_);
}
bool GeminiLiveProtocol::Start() { return true; }
bool GeminiLiveProtocol::SendAudio(std::unique_ptr<AudioStreamPacket> packet) { (void)packet; return false; }
bool GeminiLiveProtocol::IsAudioChannelOpened() const {
    std::lock_guard<std::mutex> lock(websocket_send_mutex_);
    return websocket_ && websocket_->IsConnected() && setup_complete_ && !error_occurred_;
}
bool GeminiLiveProtocol::SendText(const std::string& text) {
    bool sent = false;
    {
        std::lock_guard<std::mutex> lock(websocket_send_mutex_);
        if (!websocket_ || !websocket_->IsConnected() || !setup_complete_ || error_occurred_) return false;
        sent = websocket_->Send(text);
    }
    if (!sent) { Fail("Gemini Live send failed"); return false; }
    return true;
}
bool GeminiLiveProtocol::SendSetup() {
    cJSON* root = cJSON_CreateObject(); cJSON* setup = cJSON_AddObjectToObject(root, "setup");
    cJSON_AddStringToObject(setup, "model", model_.c_str());
    if (ecc_worker_task_ && ecc_shin_client_.IsConfigured() && model_ == "models/gemini-3.8-live") {
        cJSON* resumption = cJSON_AddObjectToObject(setup, "sessionResumption");
        if (!session_resumption_handle_.empty())
            cJSON_AddStringToObject(resumption, "handle", session_resumption_handle_.c_str());
        cJSON* compression = cJSON_AddObjectToObject(setup, "contextWindowCompression");
        cJSON_AddObjectToObject(compression, "slidingWindow");
    }
    cJSON* gen = cJSON_AddObjectToObject(setup, "generationConfig");
    cJSON* modes = cJSON_AddArrayToObject(gen, "responseModalities"); cJSON_AddItemToArray(modes, cJSON_CreateString("AUDIO"));
    cJSON* speech = cJSON_AddObjectToObject(gen, "speechConfig");
    cJSON* voice = cJSON_AddObjectToObject(speech, "voiceConfig");
    cJSON* prebuilt = cJSON_AddObjectToObject(voice, "prebuiltVoiceConfig"); cJSON_AddStringToObject(prebuilt, "voiceName", "Kore");
    cJSON* instruction = cJSON_AddObjectToObject(setup, "systemInstruction");
    cJSON* parts = cJSON_AddArrayToObject(instruction, "parts"); cJSON* part = cJSON_CreateObject();
    cJSON_AddStringToObject(part, "text", system_instruction_.c_str()); cJSON_AddItemToArray(parts, part);
    const bool supports_google_search =
        model_ == "models/gemini-3.8-live" ||
        model_ == "models/gemini-3.8-live-extended-thinking" ||
        model_ == "models/gemini-3.1-flash-live-preview";
    const bool ecc_tools_enabled =
        ecc_worker_task_ && ecc_shin_client_.IsConfigured() && model_ == "models/gemini-3.8-live";
    // Gemini Live rejects setup.tools when googleSearch and functionDeclarations
    // are mixed in the same request. Keep one tool family per session.
    const bool use_google_search = supports_google_search && !ecc_tools_enabled;
    if (use_google_search || ecc_tools_enabled) {
        cJSON* tools = cJSON_AddArrayToObject(setup, "tools");
        if (use_google_search) {
            cJSON* search_tool = cJSON_CreateObject();
            cJSON_AddObjectToObject(search_tool, "googleSearch");
            cJSON_AddItemToArray(tools, search_tool);
            system_instruction_ +=
                "\nKhi câu hỏi cần thông tin mới hoặc dữ liệu thay đổi theo thời gian, hãy chủ động sử dụng Google Search tích hợp. "
                "Ưu tiên nguồn chính thức tại Việt Nam cho giá vàng SJC, vàng nhẫn và giá xăng dầu; nêu giá, đơn vị, thời điểm cập nhật và nguồn. "
                "Không bịa giá, nguồn hoặc thời điểm. Nếu tìm kiếm không có kết quả mới hay không xác minh được nguồn, hãy nói rõ chưa lấy được dữ liệu hiện tại.";
        }
        if (ecc_tools_enabled) {
            cJSON* tool = cJSON_CreateObject();
            cJSON* declarations = cJSON_AddArrayToObject(tool, "functionDeclarations");
            auto add_tool = [declarations](const char* name, const char* description, const char* field,
                                           const char* field_description, bool required) {
                cJSON* declaration = cJSON_CreateObject();
                cJSON_AddStringToObject(declaration, "name", name);
                cJSON_AddStringToObject(declaration, "description", description);
                cJSON_AddStringToObject(declaration, "behavior", "BLOCKING");
                cJSON* parameters = cJSON_AddObjectToObject(declaration, "parameters");
                cJSON_AddStringToObject(parameters, "type", "OBJECT");
                cJSON* properties = cJSON_AddObjectToObject(parameters, "properties");
                cJSON* property = cJSON_AddObjectToObject(properties, field);
                cJSON_AddStringToObject(property, "type", "STRING");
                cJSON_AddStringToObject(property, "description", field_description);
                if (required) {
                    cJSON* required_fields = cJSON_AddArrayToObject(parameters, "required");
                    cJSON_AddItemToArray(required_fields, cJSON_CreateString(field));
                }
                cJSON_AddItemToArray(declarations, declaration);
            };
            add_tool("web_search", "Tìm kiếm thông tin mới trên Internet.", "query",
                     "Câu truy vấn tìm kiếm, tối đa 400 ký tự.", true);
            add_tool("gold_price", "Tra cứu giá vàng từ nguồn chính thức đã cấu hình.", "product",
                     "Tên sản phẩm vàng, mặc định SJC.", false);
            add_tool("fuel_price", "Tra cứu giá nhiên liệu từ nguồn chính thức đã cấu hình.", "product",
                     "Loại nhiên liệu, mặc định RON95-III.", false);
            add_tool("memory_read", "Đọc thông tin đã lưu lâu dài về người dùng và dự án.", "memory_type",
                     "Loại bộ nhớ: long_term, user_preferences, project_knowledge hoặc session.", false);
            add_tool("memory_save", "Lưu thông tin hữu ích do người dùng cung cấp vào bộ nhớ dài hạn.", "content",
                     "Thông tin ngắn gọn cần lưu, tối đa 2000 ký tự.", true);
            cJSON_AddItemToArray(tools, tool);
            system_instruction_ +=
                "\nDùng web_search của ECC Shin để tra cứu thông tin công khai mới; dùng gold_price và fuel_price để tra cứu giá từ nguồn chính thức đã cấu hình. Nếu công cụ báo lỗi, hãy nói rõ chưa lấy được dữ liệu và không lặp lại lời gọi lỗi. Khi người dùng yêu cầu ghi nhớ thông tin hữu ích, dùng memory_save; khi cần ngữ cảnh đã lưu, dùng memory_read. Chỉ lưu thông tin rõ ràng, có ích lâu dài và không lưu bí mật xác thực.";
        }
    }
    cJSON* instruction_text = cJSON_GetObjectItemCaseSensitive(part, "text");
    if (cJSON_IsString(instruction_text)) cJSON_SetValuestring(instruction_text, system_instruction_.c_str());
    std::string msg = PrintJson(root); cJSON_Delete(root);
    if (msg.empty()) return false;
    std::lock_guard<std::mutex> lock(websocket_send_mutex_);
    return websocket_ && websocket_->IsConnected() && websocket_->Send(msg);
}
bool GeminiLiveProtocol::OpenAudioChannel() {
    WebAdminServer::AddGeminiDiagnosticLog("connect_start", "Bắt đầu mở kênh Gemini Live.");
    error_occurred_ = false;
    WebAdminServer::SetGeminiRuntimeStatus("starting", "not_attempted", "not_started", "inactive");
    Settings cfg("gemini", false);
    if (!cfg.GetBool("enabled", false)) {
        WebAdminServer::AddGeminiDiagnosticLog("config_disabled", "Gemini Live đang tắt trong cấu hình.");
        Fail("Gemini Live is disabled; enable it in the local Web Admin");
        WebAdminServer::SetGeminiRuntimeStatus("disabled", "not_attempted", "not_started", "inactive",
                                               "Gemini Live is disabled in Web Admin");
        return false;
    }
    api_key_ = cfg.GetString("api_key"); model_ = cfg.GetString("model", kApiKeyModel);
    system_instruction_ = cfg.GetString("system_prompt", "Bạn là trợ lý ChatAI TPIOS. Hãy giao tiếp tự nhiên, thân thiện và rõ ràng bằng tiếng Việt. Chỉ trả lời bằng giọng nói trong phiên hội thoại thời gian thực.");
    constexpr char kSpeechPacing[] = "\nKhi trả lời bằng giọng nói tiếng Việt, hãy nói chậm rãi, rõ từng từ, tốc độ vừa phải; ngắt nghỉ tự nhiên giữa các ý và không đọc dồn dập. Giữ nguyên giọng nói đã cấu hình."; 
    if (system_instruction_.find("nói chậm rãi") == std::string::npos) system_instruction_ += kSpeechPacing;
    if (api_key_.empty()) {
        WebAdminServer::AddGeminiDiagnosticLog("missing_api_key", "Chưa có API key trong NVS.");
        Fail("Gemini API key is not configured in local device settings");
        WebAdminServer::SetGeminiRuntimeStatus("not_configured", "not_attempted", "not_started", "inactive",
                                               "Gemini API key is not configured in NVS");
        return false;
    }
    if (model_.rfind("models/", 0) != 0) model_ = "models/" + model_;
    error_occurred_ = false; closing_ = false; listening_ = false; output_turn_started_ = false;
    std::fill(session_resumption_handle_.begin(), session_resumption_handle_.end(), '\0');
    session_resumption_handle_.clear();
    const bool skip_resume = skip_session_resume_once_;
    skip_session_resume_once_ = false;
    if (!skip_resume && ecc_worker_task_ && ecc_shin_client_.IsConfigured()) {
        // Avoid sharing the ECC HTTP client with a still-running worker from the previous session.
        for (int wait = 0; ecc_worker_busy_ && wait < 180; ++wait) vTaskDelay(pdMS_TO_TICKS(50));
        if (!ecc_worker_busy_ && (!ecc_work_queue_ || uxQueueMessagesWaiting(ecc_work_queue_) == 0)) {
            std::lock_guard<std::mutex> ecc_lock(ecc_client_mutex_);
            if (!ecc_shin_client_.LoadSessionHandle(session_resumption_handle_))
                WebAdminServer::AddGeminiDiagnosticLog("session_resume_load_failed", "Không tải được session handle; sẽ mở phiên Gemini mới.");
            else if (!session_resumption_handle_.empty())
                WebAdminServer::AddGeminiDiagnosticLog("session_resume_loaded", "Đã tải session handle để khôi phục Gemini Live.");
        } else {
            WebAdminServer::AddGeminiDiagnosticLog("session_resume_skipped", "ECC worker còn xử lý yêu cầu trước; mở phiên Gemini mới để tránh truy cập đồng thời.");
        }
    }
    output_samples_received_ = output_samples_queued_ = 0; output_buffer_rejects_ = 0;
    output_buffer_warning_logged_ = audio_chunk_reject_logged_ = false;
    setup_complete_ = false; last_server_error_.clear();
    xEventGroupClearBits(event_group_, kSetupComplete | kSetupFailed);
    auto* network = Board::GetInstance().GetNetwork();
    if (!network) {
        WebAdminServer::AddGeminiDiagnosticLog("network_unavailable", "Không lấy được network interface.");
        Fail("Gemini Live network interface is unavailable");
        WebAdminServer::SetGeminiRuntimeStatus("failed", "network_unavailable", "not_started", "inactive",
                                               "Gemini Live network interface is unavailable");
        return false;
    }
    auto socket = network->CreateWebSocket(1);
    if (!socket) { WebAdminServer::AddGeminiDiagnosticLog("websocket_create_failed", "Không tạo được WebSocket."); Fail("Failed to create Gemini Live WebSocket"); return false; }
    {
        std::lock_guard<std::mutex> lock(websocket_send_mutex_);
        websocket_ = std::shared_ptr<WebSocket>(std::move(socket));
    }
    // The Gemini Developer API raw WebSocket contract requires ?key= in the
    // handshake URL. patch_wifi_portal.py redacts query strings from transport logs.
    binary_frame_warning_logged_ = false;
    large_message_diagnostic_logged_ = false;
    websocket_->OnData([this](const char* data, size_t size, bool binary) {
        if (!size) {
            if (binary) {
                if (!binary_frame_warning_logged_) {
                    WebAdminServer::AddGeminiDiagnosticLog("ws_binary_frame_ignored", "Bỏ qua frame nhị phân rỗng; chờ message JSON Gemini.");
                    binary_frame_warning_logged_ = true;
                }
                return;
            }
            WebAdminServer::AddGeminiDiagnosticLog("ws_empty_message", "WebSocket nhận message rỗng.");
            ESP_LOGE(TAG, "Gemini Live sent an empty text WebSocket message");
            Fail("Gemini Live sent an empty WebSocket message");
            return;
        }
        if (size > kMaxMessage) {
            constexpr uint32_t kInternalCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
            constexpr uint32_t kPsramCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
            const size_t internal_free = heap_caps_get_free_size(kInternalCaps);
            const size_t internal_largest = heap_caps_get_largest_free_block(kInternalCaps);
            const size_t psram_free = heap_caps_get_free_size(kPsramCaps);
            const size_t psram_largest = heap_caps_get_largest_free_block(kPsramCaps);
            char detail[180]{};
            std::snprintf(detail, sizeof(detail),
                          "size=%u limit=%u type=%s opcode=0x%02x int_free=%u int_largest=%u psram_free=%u psram_largest=%u",
                          static_cast<unsigned>(size), static_cast<unsigned>(kMaxMessage),
                          binary ? "binary" : "text", binary ? 0x02 : 0x01,
                          static_cast<unsigned>(internal_free),
                          static_cast<unsigned>(internal_largest),
                          static_cast<unsigned>(psram_free),
                          static_cast<unsigned>(psram_largest));
            WebAdminServer::AddGeminiDiagnosticLog("ws_message_oversized", detail);
            ESP_LOGE(TAG, "Gemini Live message too large: %s", detail);
            Fail("Gemini Live WebSocket message exceeds the 64 KiB receive limit");
            return;
        }

        // Gemini Live server events are JSON. Audio is base64 inside JSON
        // inlineData, not a raw WebSocket binary audio frame. Accept a binary
        // frame only if its payload is still a valid JSON object; never guess
        // the meaning or sample format of arbitrary binary bytes.
        constexpr uint32_t kInternalCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
        constexpr uint32_t kPsramCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
        const bool large_message = size > kBaselineMessageSize;
        const size_t internal_before = large_message ? heap_caps_get_free_size(kInternalCaps) : 0;
        const size_t psram_before = large_message ? heap_caps_get_free_size(kPsramCaps) : 0;
        cJSON* root = cJSON_ParseWithLength(data, size);
        if (!root || !cJSON_IsObject(root)) {
            if (root) cJSON_Delete(root);
            if (binary) {
                if (!binary_frame_warning_logged_) {
                    WebAdminServer::AddGeminiDiagnosticLog("ws_binary_frame_ignored", "Bỏ qua frame nhị phân không chứa JSON Gemini hợp lệ; tiếp tục chờ setupComplete.");
                    ESP_LOGW(TAG, "Ignoring unsupported Gemini binary WebSocket frame (%u bytes)", static_cast<unsigned>(size));
                    binary_frame_warning_logged_ = true;
                }
                return;
            }
            WebAdminServer::AddGeminiDiagnosticLog("json_parse_failed", "Không phân tích được JSON object từ Gemini.");
            Fail("Gemini Live returned invalid JSON");
            return;
        }
        if (binary && !binary_frame_warning_logged_) {
            WebAdminServer::AddGeminiDiagnosticLog("ws_binary_json_frame", "Nhận frame nhị phân có JSON hợp lệ; xử lý như message Gemini.");
            binary_frame_warning_logged_ = true;
        }
        HandleServerMessage(root);
        cJSON_Delete(root);
        if (large_message && !large_message_diagnostic_logged_) {
            char detail[180]{};
            std::snprintf(detail, sizeof(detail),
                          "size=%u legacy_limit=%u current_limit=%u type=%s int_free=%u->%u psram_free=%u->%u",
                          static_cast<unsigned>(size), static_cast<unsigned>(kBaselineMessageSize),
                          static_cast<unsigned>(kMaxMessage), binary ? "binary" : "text",
                          static_cast<unsigned>(internal_before),
                          static_cast<unsigned>(heap_caps_get_free_size(kInternalCaps)),
                          static_cast<unsigned>(psram_before),
                          static_cast<unsigned>(heap_caps_get_free_size(kPsramCaps)));
            WebAdminServer::AddGeminiDiagnosticLog("ws_large_message", detail);
            ESP_LOGI(TAG, "Accepted large Gemini message: %s", detail);
            large_message_diagnostic_logged_ = true;
        }
        last_incoming_time_ = std::chrono::steady_clock::now();
    });
    websocket_->OnError([this](const NetworkError& error) {
        if (!closing_) {
            if (!setup_complete_) xEventGroupSetBits(event_group_, kSetupFailed);
            const std::string detail = error.ToString();
            WebAdminServer::AddGeminiDiagnosticLog("transport_error", detail);
            Fail("Gemini Live transport error: " + detail);
            WebAdminServer::SetGeminiRuntimeStatus("failed", TransportFailureStage(error.code),
                                                   setup_complete_ ? "complete" : "failed",
                                                   "inactive", detail.substr(0, 240));
        }
    });
    websocket_->OnDisconnected([this]() {
        ecc_work_generation_.fetch_add(1);
        if (!setup_complete_) xEventGroupSetBits(event_group_, kSetupFailed);
        setup_complete_ = false; listening_ = false; audio_service_.EnablePcmBridge(false); audio_service_.EnablePcmPlaybackMode(false); audio_service_.ClearPcmPlayback();
        if (!closing_ && !error_occurred_) {
            WebAdminServer::AddGeminiDiagnosticLog("websocket_disconnected", "WebSocket bị ngắt ngoài thao tác đóng chủ động.");
            WebAdminServer::SetGeminiRuntimeStatus("disconnected", "disconnected", "disconnected",
                                                   "inactive", "Gemini Live WebSocket was disconnected");
        }
        if (!closing_ && channel_open_notified_.exchange(false) && on_audio_channel_closed_) on_audio_channel_closed_();
    });
    const std::string url = std::string(kUrl) + "?key=" + UrlEncode(api_key_);
    std::fill(api_key_.begin(), api_key_.end(), '\0');
    api_key_.clear();
    WebAdminServer::SetGeminiRuntimeStatus("connecting", "connecting", "not_started", "inactive");
    if (auto connected = websocket_->Connect(url.c_str()); !connected) {
        const NetworkError error = connected.error();
        WebAdminServer::AddGeminiDiagnosticLog("connect_failed", error.ToString());
        const std::string detail = error.ToString();
        Fail("Gemini Live connection failed: " + detail);
        WebAdminServer::SetGeminiRuntimeStatus("failed", TransportFailureStage(error.code),
                                               "not_started", "inactive",
                                               detail.substr(0, 240));
        CloseAudioChannel(false);
        return false;
    }
    WebAdminServer::AddGeminiDiagnosticLog("websocket_connected", "WebSocket handshake thành công.");
    WebAdminServer::SetGeminiRuntimeStatus("websocket_connected", "connected", "not_started", "inactive");
    if (!SendSetup()) {
        WebAdminServer::AddGeminiDiagnosticLog("setup_send_failed", "Không gửi được setup message.");
        Fail("Could not send Gemini Live setup");
        WebAdminServer::SetGeminiRuntimeStatus("failed", "connected", "failed", "inactive",
                                               "Could not send Gemini Live setup");
        CloseAudioChannel(false);
        return false;
    }
    WebAdminServer::SetGeminiRuntimeStatus("setup_waiting", "connected", "waiting", "inactive");
    EventBits_t bits = xEventGroupWaitBits(event_group_, kSetupComplete | kSetupFailed, pdTRUE, pdFALSE, pdMS_TO_TICKS(20000));
    if (!(bits & kSetupComplete)) {
        const bool setup_failed = (bits & kSetupFailed) != 0;
        const std::string detail = !last_server_error_.empty()
            ? last_server_error_
            : (setup_failed ? "Gemini Live setup failed before setupComplete"
                            : "Gemini Live setup timed out");
        WebAdminServer::AddGeminiDiagnosticLog(setup_failed ? "setup_failed" : "setup_timeout", detail);
        const bool transport_connected = websocket_ && websocket_->IsConnected();
        Fail(detail);
        WebAdminServer::SetGeminiRuntimeStatus("failed",
                                               transport_connected ? "connected" : "disconnected",
                                               setup_failed ? "failed" : "timeout",
                                               "inactive", detail.substr(0, 240));
        const bool attempted_session_resume = !session_resumption_handle_.empty();
        CloseAudioChannel(false);
        if (attempted_session_resume && !skip_resume) {
            WebAdminServer::AddGeminiDiagnosticLog("session_resume_rejected", "Gemini từ chối session handle; xóa handle cũ và thử mở phiên mới một lần.");
            {
                std::lock_guard<std::mutex> ecc_lock(ecc_client_mutex_);
                ecc_shin_client_.ClearSessionHandle();
            }
            session_resumption_handle_.clear();
            skip_session_resume_once_ = true;
            return OpenAudioChannel();
        }
        return false;
    }
    setup_complete_ = true;
    if (!audio_service_.EnablePcmPlaybackMode(true)) {
        Fail("Gemini PCM playback buffer allocation failed");
        CloseAudioChannel(false);
        return false;
    }
    last_incoming_time_ = std::chrono::steady_clock::now();
    WebAdminServer::SetGeminiRuntimeStatus("ready", "connected", "complete", "active");
    channel_open_notified_ = true; if (on_connected_) on_connected_(); if (on_audio_channel_opened_) on_audio_channel_opened_();
    WebAdminServer::AddGeminiDiagnosticLog("setup_complete", "Gemini xác nhận setup; phiên sẵn sàng.");
    ESP_LOGI(TAG, "Gemini Live session ready; model=%s", model_.c_str()); return true;
}
void GeminiLiveProtocol::CloseAudioChannel(bool send_goodbye) {
    (void)send_goodbye; closing_ = true; listening_ = false; setup_complete_ = false;
    ecc_work_generation_.fetch_add(1);
    std::fill(session_resumption_handle_.begin(), session_resumption_handle_.end(), '\0');
    session_resumption_handle_.clear();
    audio_service_.EnablePcmBridge(false); audio_service_.EnablePcmPlaybackMode(false); audio_service_.ClearPcmPlayback();
    if (!error_occurred_) {
        WebAdminServer::SetGeminiRuntimeStatus("closed", "disconnected", "not_active", "inactive");
    }
    const bool notify_closed = channel_open_notified_.exchange(false);
    api_key_.clear();
    std::shared_ptr<WebSocket> socket;
    {
        std::lock_guard<std::mutex> lock(websocket_send_mutex_);
        socket = std::move(websocket_);
    }
    if (socket) socket->Close();
    if (notify_closed && on_audio_channel_closed_) on_audio_channel_closed_();
}
void GeminiLiveProtocol::SendStartListening(ListeningMode mode) {
    (void)mode;
    if (IsAudioChannelOpened()) {
        audio_service_.EnablePcmBridge(true);
        listening_ = true;
        WebAdminServer::SetGeminiRuntimeStatus("listening", "connected", "complete", "listening");
    }
}
void GeminiLiveProtocol::SendStopListening() {
    if (!IsAudioChannelOpened()) { listening_ = false; return; }
    ProcessPending(); listening_ = false; audio_service_.EnablePcmBridge(false); SendAudioStreamEnd();
    WebAdminServer::SetGeminiRuntimeStatus("thinking", "connected", "complete", "active");
}
void GeminiLiveProtocol::SendAbortSpeaking(AbortReason reason) {
    (void)reason;
    audio_service_.ClearPcmPlayback();
    if (IsAudioChannelOpened()) {
        WebAdminServer::SetGeminiRuntimeStatus("ready", "connected", "complete", "active");
    }
}
void GeminiLiveProtocol::SendWakeWordDetected(const std::string& word) { (void)word; }
bool GeminiLiveProtocol::SendAudioChunk(const int16_t* samples, size_t count) {
    if (!samples || !count || !IsAudioChannelOpened()) return false;
    std::string b64 = Encode64(reinterpret_cast<const uint8_t*>(samples), count * sizeof(int16_t)); if (b64.empty()) return false;
    cJSON* root = cJSON_CreateObject(); cJSON* realtime = cJSON_AddObjectToObject(root, "realtimeInput");
    cJSON* audio = cJSON_AddObjectToObject(realtime, "audio"); cJSON_AddStringToObject(audio, "mimeType", "audio/pcm;rate=16000");
    cJSON_AddStringToObject(audio, "data", b64.c_str()); std::string msg = PrintJson(root); cJSON_Delete(root);
    return !msg.empty() && SendText(msg);
}
bool GeminiLiveProtocol::SendAudioStreamEnd() {
    cJSON* root = cJSON_CreateObject(); cJSON* realtime = cJSON_AddObjectToObject(root, "realtimeInput"); cJSON_AddBoolToObject(realtime, "audioStreamEnd", true);
    std::string msg = PrintJson(root); cJSON_Delete(root); return !msg.empty() && SendText(msg);
}
void GeminiLiveProtocol::ProcessPending() {
    if (!listening_ || !IsAudioChannelOpened()) return;
    std::vector<int16_t> pcm;
    while (audio_service_.PopPcmInput(pcm)) {
        for (size_t i = 0; i < pcm.size(); i += kInputChunkSamples) {
            size_t n = std::min(kInputChunkSamples, pcm.size() - i);
            if (!SendAudioChunk(pcm.data() + i, n)) { Fail("Gemini Live could not send microphone audio"); audio_service_.EnablePcmBridge(false); return; }
        }
        pcm.clear();
    }
}
void GeminiLiveProtocol::HandleServerMessage(const cJSON* root) {
    const cJSON* tool_call = cJSON_GetObjectItem(root, "toolCall");
    if (cJSON_IsObject(tool_call)) {
        HandleToolCall(tool_call);
        return;
    }
    if (cJSON_IsObject(cJSON_GetObjectItem(root, "toolCallCancellation"))) {
        ecc_work_generation_.fetch_add(1);
        WebAdminServer::AddGeminiDiagnosticLog("tool_call_cancelled", "Gemini cancelled pending ECC work; an in-flight HTTP request may continue until its bounded timeout.");
        return;
    }
    const cJSON* resumption_update = cJSON_GetObjectItemCaseSensitive(root, "sessionResumptionUpdate");
    if (cJSON_IsObject(resumption_update)) {
        const cJSON* resumable = cJSON_GetObjectItemCaseSensitive(resumption_update, "resumable");
        const cJSON* handle = cJSON_GetObjectItemCaseSensitive(resumption_update, "newHandle");
        if (cJSON_IsTrue(resumable) && cJSON_IsString(handle) && handle->valuestring && handle->valuestring[0]) {
            // Session persistence is an optional ECC feature. Gemini Live must not
            // enqueue a backend write when the user has not provisioned ECC credentials.
            bool ecc_configured = false;
            {
                std::lock_guard<std::mutex> ecc_lock(ecc_client_mutex_);
                ecc_configured = ecc_shin_client_.IsConfigured();
            }
            if (!ecc_configured) {
                WebAdminServer::AddGeminiDiagnosticLog(
                    "session_resume_save_skipped",
                    "ECC Shin chưa có cấu hình Backend URL/Device ID/Device Secret hợp lệ; bỏ qua lưu session, Gemini vẫn tiếp tục.");
            } else if (!QueueSessionHandle(handle->valuestring)) {
                WebAdminServer::AddGeminiDiagnosticLog(
                    "session_resume_save_queue_full",
                    "Không thể xếp hàng lưu session handle; sẽ tiếp tục phiên hiện tại.");
            }
            std::fill(handle->valuestring, handle->valuestring + std::strlen(handle->valuestring), '\0');
        } else if (cJSON_IsFalse(resumable) && !QueueClearSessionHandle()) {
            WebAdminServer::AddGeminiDiagnosticLog("session_resume_clear_queue_full", "Không thể xếp hàng xóa session handle không còn resumable.");
        }
        return;
    }
    if (cJSON_IsObject(cJSON_GetObjectItem(root, "setupComplete"))) {
        WebAdminServer::SetGeminiRuntimeStatus("setup_complete", "connected", "complete", "inactive");
        xEventGroupSetBits(event_group_, kSetupComplete);
        return;
    }
    const cJSON* error = cJSON_GetObjectItem(root, "error");
    if (cJSON_IsObject(error)) {
        const cJSON* code = cJSON_GetObjectItem(error, "code");
        const cJSON* status = cJSON_GetObjectItem(error, "status");
        const cJSON* message = cJSON_GetObjectItem(error, "message");
        last_server_error_.clear();
        if (cJSON_IsNumber(code)) last_server_error_ = "HTTP " + std::to_string(code->valueint) + " ";
        if (cJSON_IsString(status)) last_server_error_ += std::string(status->valuestring) + ": ";
        last_server_error_ += cJSON_IsString(message) ? message->valuestring : "Gemini Live server error";
        WebAdminServer::AddGeminiDiagnosticLog("server_error", last_server_error_);
        xEventGroupSetBits(event_group_, kSetupFailed);
        Fail(last_server_error_);
        return;
    }
    const cJSON* content = cJSON_GetObjectItem(root, "serverContent");
    if (cJSON_IsObject(content)) {
        HandleServerContent(content);
    } else {
        const cJSON* input = cJSON_GetObjectItem(root, "inputTranscription");
        if (cJSON_IsObject(input)) { const cJSON* t = cJSON_GetObjectItem(input, "text"); if (cJSON_IsString(t)) EmitTranscript("stt", nullptr, t->valuestring); }
        const cJSON* output = cJSON_GetObjectItem(root, "outputTranscription");
        if (cJSON_IsObject(output)) { const cJSON* t = cJSON_GetObjectItem(output, "text"); if (cJSON_IsString(t)) { if (!output_turn_started_) { output_turn_started_ = true; EmitTranscript("tts", "start", ""); WebAdminServer::SetGeminiRuntimeStatus("speaking", "connected", "complete", "speaking"); } EmitTranscript("tts", "sentence_start", t->valuestring); } }
    }
    if (cJSON_IsObject(cJSON_GetObjectItem(root, "goAway"))) ESP_LOGW(TAG, "Gemini Live server requested session shutdown");
}
void GeminiLiveProtocol::HandleToolCall(const cJSON* tool_call) {
    if (!ecc_work_queue_ || !ecc_worker_task_) {
        Fail("ECC Shin worker is unavailable");
        return;
    }
    std::string payload = PrintJson(const_cast<cJSON*>(tool_call));
    if (payload.empty() || payload.size() > 32 * 1024) {
        Fail("Gemini Live ECC function call exceeds the worker queue limit");
        return;
    }
    auto* item = new (std::nothrow) EccWorkItem();
    if (!item) { Fail("Not enough memory to queue ECC function call"); return; }
    item->payload = std::move(payload);
    item->generation = ecc_work_generation_.load();
    if (xQueueSend(ecc_work_queue_, &item, 0) != pdTRUE) {
        delete item;
        ecc_work_generation_.fetch_add(1);
        WebAdminServer::AddGeminiDiagnosticLog("ecc_worker_busy", "ECC worker queue is full; function call was rejected.");
        Fail("ECC Shin worker queue is busy");
    }
}

bool GeminiLiveProtocol::QueueClearSessionHandle() {
    if (!ecc_work_queue_ || !ecc_worker_task_) return false;
    auto* item = new (std::nothrow) EccWorkItem();
    if (!item) return false;
    item->generation = ecc_work_generation_.load();
    item->clear_session_handle = true;
    if (xQueueSend(ecc_work_queue_, &item, 0) != pdTRUE) { delete item; return false; }
    return true;
}

bool GeminiLiveProtocol::QueueSessionHandle(const char* handle) {
    if (!handle || !*handle || !ecc_work_queue_ || !ecc_worker_task_) return false;
    const size_t length = std::strlen(handle);
    if (length > 4096) return false;
    auto* item = new (std::nothrow) EccWorkItem();
    if (!item) return false;
    item->payload.assign(handle, length);
    item->generation = ecc_work_generation_.load();
    item->save_session_handle = true;
    if (xQueueSend(ecc_work_queue_, &item, 0) != pdTRUE) { delete item; return false; }
    WebAdminServer::AddGeminiDiagnosticLog("session_resume_save_queued", "Đã xếp hàng lưu session handle an toàn.");
    return true;
}

void GeminiLiveProtocol::EccWorkerTask(void* context) {
    auto* self = static_cast<GeminiLiveProtocol*>(context);
    for (;;) {
        EccWorkItem* item = nullptr;
        if (xQueueReceive(self->ecc_work_queue_, &item, portMAX_DELAY) != pdTRUE) continue;
        if (!item) break;
        self->ecc_worker_busy_ = true;
        if (item->save_session_handle || item->clear_session_handle ||
            (!self->closing_ && item->generation == self->ecc_work_generation_.load())) {
            if (item->save_session_handle) {
                bool saved = false;
                std::string failure_reason;
                {
                    std::lock_guard<std::mutex> ecc_lock(self->ecc_client_mutex_);
                    saved = self->ecc_shin_client_.SaveSessionHandle(item->payload, failure_reason);
                }
                if (!saved)
                    WebAdminServer::AddGeminiDiagnosticLog("session_resume_save_failed", failure_reason.empty() ? "unknown_failure" : failure_reason);
            } else if (item->clear_session_handle) {
                bool cleared = false;
                {
                    std::lock_guard<std::mutex> ecc_lock(self->ecc_client_mutex_);
                    cleared = self->ecc_shin_client_.ClearSessionHandle();
                }
                if (!cleared)
                    WebAdminServer::AddGeminiDiagnosticLog("session_resume_clear_failed", "Backend chưa xóa được session handle cũ.");
            } else {
                self->ProcessToolCallJob(item->payload, item->generation);
            }
        }
        if (item->save_session_handle)
            std::fill(item->payload.begin(), item->payload.end(), '\0');
        delete item;
        self->ecc_worker_busy_ = false;
    }
    xEventGroupSetBits(self->event_group_, kEccWorkerStopped);
    vTaskDelete(nullptr);
}

void GeminiLiveProtocol::ProcessToolCallJob(const std::string& payload, uint32_t generation) {
    cJSON* tool_call = cJSON_ParseWithLength(payload.data(), payload.size());
    const cJSON* calls = tool_call ? cJSON_GetObjectItemCaseSensitive(tool_call, "functionCalls") : nullptr;
    if (!cJSON_IsArray(calls)) {
        if (tool_call) cJSON_Delete(const_cast<cJSON*>(tool_call));
        if (generation == ecc_work_generation_.load() && !closing_) Fail("Gemini Live sent a malformed toolCall event");
        return;
    }
    cJSON* message = cJSON_CreateObject();
    cJSON* tool_response = cJSON_AddObjectToObject(message, "toolResponse");
    cJSON* responses = cJSON_AddArrayToObject(tool_response, "functionResponses");
    size_t call_count = 0;
    const cJSON* call = nullptr;
    cJSON_ArrayForEach(call, calls) {
        const cJSON* id = cJSON_GetObjectItemCaseSensitive(call, "id");
        const cJSON* name = cJSON_GetObjectItemCaseSensitive(call, "name");
        const cJSON* args = cJSON_GetObjectItemCaseSensitive(call, "args");
        if (!cJSON_IsString(id) || !cJSON_IsString(name) || !id->valuestring || !name->valuestring) continue;
        ++call_count;
        const std::string tool_name(name->valuestring);
        WebAdminServer::AddGeminiDiagnosticLog("tool_call", tool_name);
        cJSON* function_response = cJSON_CreateObject();
        cJSON_AddStringToObject(function_response, "id", id->valuestring);
        cJSON_AddStringToObject(function_response, "name", name->valuestring);
        cJSON* result = nullptr;
        if (call_count > 8) {
            result = cJSON_CreateObject();
            cJSON_AddStringToObject(result, "status", "error");
            cJSON_AddBoolToObject(result, "retryable", false);
            cJSON_AddStringToObject(result, "message", "Too many function calls in one event.");
        } else {
            {
                std::lock_guard<std::mutex> ecc_lock(ecc_client_mutex_);
                result = ecc_shin_client_.ExecuteTool(tool_name, args);
            }
        }
        if (!result) {
            result = cJSON_CreateObject();
            cJSON_AddStringToObject(result, "status", "error");
            cJSON_AddBoolToObject(result, "retryable", false);
            cJSON_AddStringToObject(result, "message", "The tool could not produce a response.");
        }
        cJSON_AddItemToObject(function_response, "response", result);
        cJSON_AddItemToArray(responses, function_response);
        if (generation != ecc_work_generation_.load() || closing_) break;
    }
    if (generation != ecc_work_generation_.load() || closing_) {
        cJSON_Delete(message);
        cJSON_Delete(const_cast<cJSON*>(tool_call));
        WebAdminServer::AddGeminiDiagnosticLog("ecc_tool_cancelled", "Bỏ kết quả ECC đã bị Gemini hủy hoặc phiên đã đóng.");
        return;
    }
    if (call_count == 0) {
        cJSON_Delete(message);
        cJSON_Delete(const_cast<cJSON*>(tool_call));
        Fail("Gemini Live sent an empty or invalid functionCalls list");
        return;
    }
    std::string encoded = PrintJson(message);
    cJSON_Delete(message);
    cJSON_Delete(const_cast<cJSON*>(tool_call));
    if (encoded.empty() || !SendText(encoded)) {
        if (!closing_) Fail("Could not send ECC Shin toolResponse to Gemini Live");
        return;
    }
    WebAdminServer::AddGeminiDiagnosticLog("tool_response_sent", std::to_string(call_count) + " response(s)");
}

void GeminiLiveProtocol::HandleServerContent(const cJSON* content) {
    if (cJSON_IsTrue(cJSON_GetObjectItem(content, "interrupted"))) { audio_service_.ClearPcmPlayback(); EmitTtsStop(); }
    const cJSON* input = cJSON_GetObjectItem(content, "inputTranscription");
    if (cJSON_IsObject(input)) { const cJSON* t = cJSON_GetObjectItem(input, "text"); if (cJSON_IsString(t)) EmitTranscript("stt", nullptr, t->valuestring); }
    const cJSON* output = cJSON_GetObjectItem(content, "outputTranscription");
    if (cJSON_IsObject(output)) { const cJSON* t = cJSON_GetObjectItem(output, "text"); if (cJSON_IsString(t)) { if (!output_turn_started_) { output_turn_started_ = true; EmitTranscript("tts", "start", ""); WebAdminServer::SetGeminiRuntimeStatus("speaking", "connected", "complete", "speaking"); } EmitTranscript("tts", "sentence_start", t->valuestring); } }
    const cJSON* turn = cJSON_GetObjectItem(content, "modelTurn"); const cJSON* parts = cJSON_IsObject(turn) ? cJSON_GetObjectItem(turn, "parts") : nullptr;
    if (cJSON_IsArray(parts)) { const cJSON* part = nullptr; cJSON_ArrayForEach(part, parts) HandleAudioPart(part); }
    if (cJSON_IsTrue(cJSON_GetObjectItem(content, "turnComplete"))) {
        if (output_samples_received_ || output_buffer_rejects_) {
            char detail[192]{};
            std::snprintf(detail, sizeof(detail), "pcm_samples=%u pcm_ms=%u queued_samples=%u buffer_rejects=%lu",
                          static_cast<unsigned>(output_samples_received_),
                          static_cast<unsigned>(output_samples_received_ * 1000 / 24000),
                          static_cast<unsigned>(output_samples_queued_),
                          static_cast<unsigned long>(output_buffer_rejects_));
            WebAdminServer::AddGeminiDiagnosticLog("GEMINI_AUDIO_RX", detail);
        }
        audio_service_.CompletePcmPlaybackTurn();
        EmitTtsStop();
        WebAdminServer::SetGeminiRuntimeStatus("ready", "connected", "complete", "active");
        output_samples_received_ = output_samples_queued_ = 0;
        output_buffer_rejects_ = 0;
        output_buffer_warning_logged_ = audio_chunk_reject_logged_ = false;
    }
}
void GeminiLiveProtocol::HandleAudioPart(const cJSON* part) {
    const cJSON* in = cJSON_GetObjectItem(part, "inlineData");
    if (!cJSON_IsObject(in)) return;
    const cJSON* mime = cJSON_GetObjectItem(in, "mimeType");
    const cJSON* data = cJSON_GetObjectItem(in, "data");
    if (!cJSON_IsString(data) || !cJSON_IsString(mime) ||
        std::string(mime->valuestring).find("audio/pcm;rate=24000") == std::string::npos) {
        ESP_LOGW(TAG, "Ignoring Gemini audio chunk with unsupported MIME type");
        return;
    }
    const size_t encoded_size = std::strlen(data->valuestring);
    if (encoded_size > kMaxAudioBase64Bytes) {
        if (!audio_chunk_reject_logged_) {
            char detail[112]{};
            std::snprintf(detail, sizeof(detail), "base64_bytes=%u limit=%u",
                          static_cast<unsigned>(encoded_size), static_cast<unsigned>(kMaxAudioBase64Bytes));
            WebAdminServer::AddGeminiDiagnosticLog("audio_chunk_oversized", detail);
            audio_chunk_reject_logged_ = true;
        }
        return;
    }
    std::vector<uint8_t> decoded;
    if (!Decode64(data->valuestring, encoded_size, decoded) || decoded.size() < 2 || decoded.size() % 2) {
        if (!audio_chunk_reject_logged_) {
            WebAdminServer::AddGeminiDiagnosticLog("audio_chunk_decode_failed", "Gemini PCM Base64 payload was invalid");
            audio_chunk_reject_logged_ = true;
        }
        return;
    }
    if (!output_turn_started_) {
        output_samples_received_ = output_samples_queued_ = 0;
        output_buffer_rejects_ = 0;
        output_buffer_warning_logged_ = audio_chunk_reject_logged_ = false;
        output_turn_started_ = true;
        EmitTranscript("tts", "start", "");
        WebAdminServer::SetGeminiRuntimeStatus("speaking", "connected", "complete", "speaking");
    }
    const size_t sample_count = decoded.size() / sizeof(int16_t);
    output_samples_received_ += sample_count;
    if (audio_service_.PushPcmPlayback(decoded.data(), decoded.size())) {
        output_samples_queued_ += sample_count;
    } else {
        ++output_buffer_rejects_;
        if (!output_buffer_warning_logged_) {
            char detail[128]{};
            std::snprintf(detail, sizeof(detail), "pcm_samples=%u pcm_bytes=%u",
                          static_cast<unsigned>(sample_count),
                          static_cast<unsigned>(decoded.size()));
            WebAdminServer::AddGeminiDiagnosticLog(
                "audio_playback_buffer_reject",
                detail);
            ESP_LOGE(TAG, "Gemini PCM buffer rejected audio: %s", detail);
            output_buffer_warning_logged_ = true;
        }
    }
}
void GeminiLiveProtocol::EmitTranscript(const char* type, const char* state, const char* text) {
    if (!on_incoming_json_) {
        return;
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", type);
    if (state) {
        cJSON_AddStringToObject(root, "state", state);
    }
    if (text) {
        cJSON_AddStringToObject(root, "text", text);
    }
    on_incoming_json_(root); cJSON_Delete(root);
}
void GeminiLiveProtocol::EmitTtsStop() {
    if (output_turn_started_) {
        EmitTranscript("tts", "stop", "");
        output_turn_started_ = false;
        listening_ = false;
        audio_service_.EnablePcmBridge(false);
        WebAdminServer::SetGeminiRuntimeStatus("ready", "connected", "complete", "active");
    }
    output_samples_received_ = output_samples_queued_ = 0;
    output_buffer_rejects_ = 0;
    output_buffer_warning_logged_ = audio_chunk_reject_logged_ = false;
}
void GeminiLiveProtocol::Fail(const std::string& message) {
    if (error_occurred_) return;
    WebAdminServer::AddGeminiDiagnosticLog("protocol_failure", message.substr(0, 180));
    error_occurred_ = true;
    listening_ = false;
    audio_service_.EnablePcmBridge(false);
    audio_service_.EnablePcmPlaybackMode(false);
    audio_service_.ClearPcmPlayback();
    if (!setup_complete_ && event_group_) xEventGroupSetBits(event_group_, kSetupFailed);
    WebAdminServer::SetGeminiRuntimeStatus("failed", "error",
                                           setup_complete_ ? "complete" : "failed",
                                           "inactive", message.substr(0, 240));
    if (on_network_error_) on_network_error_(message.substr(0, 240));
}
