#ifndef CHATAI_GEMINI_LIVE_PROTOCOL_H
#define CHATAI_GEMINI_LIVE_PROTOCOL_H
#include "protocol.h"
#include "audio_service.h"
#include <web_socket.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>
#include <cstdint>
#include <atomic>
#include <memory>
#include <mutex>
class GeminiLiveProtocol final : public Protocol {
public:
    explicit GeminiLiveProtocol(AudioService& audio_service);
    ~GeminiLiveProtocol() override;
    bool Start() override;
    bool OpenAudioChannel() override;
    void CloseAudioChannel(bool send_goodbye = true) override;
    bool IsAudioChannelOpened() const override;
    bool SendAudio(std::unique_ptr<AudioStreamPacket> packet) override;
    void ProcessPending() override;
    void SendStartListening(ListeningMode mode) override;
    void SendStopListening() override;
    void SendAbortSpeaking(AbortReason reason) override;
    void SendWakeWordDetected(const std::string& wake_word) override;
    bool IsRecovering() const override { return recovering_.load(); }
    static bool IsSessionReady();
    static bool SendUserTextMessage(const std::string& text);
private:
    static constexpr EventBits_t kSetupComplete = BIT0;
    static constexpr EventBits_t kSetupFailed = BIT1;
    static constexpr size_t kInputChunkSamples = 320;
    static std::mutex active_instance_mutex_;
    static GeminiLiveProtocol* active_instance_;
    AudioService& audio_service_;
    std::shared_ptr<WebSocket> websocket_;
    mutable std::mutex websocket_send_mutex_;
    std::mutex websocket_callback_mutex_;
    EventGroupHandle_t event_group_ = nullptr;
    std::atomic<bool> setup_complete_{false}, listening_{false}, closing_{false};
    std::atomic<bool> channel_open_notified_{false};
    std::atomic<bool> recovering_{false}, recovery_cancelled_{false}, recovery_task_running_{false};
    std::atomic<bool> resume_listening_after_recovery_{false};
    std::atomic<uint32_t> session_generation_{0};
    std::atomic<bool> output_turn_started_{false};
    std::atomic<bool> tavily_search_running_{false};
    size_t output_samples_received_ = 0;
    size_t output_samples_queued_ = 0;
    uint32_t output_buffer_rejects_ = 0;
    bool output_buffer_warning_logged_ = false;
    bool audio_chunk_reject_logged_ = false;
    bool binary_frame_warning_logged_ = false;
    bool large_message_diagnostic_logged_ = false;
    std::string api_key_, model_, system_instruction_, last_server_error_;
    bool SendText(const std::string& text) override;
    bool SendSetup();
    bool StartRecovery(const std::string& reason);
    static void RecoveryTaskEntry(void* arg);
    void RecoveryTask();
    void CloseWebSocket();
    bool SendAudioChunk(const int16_t* samples, size_t count);
    bool SendAudioStreamEnd();
    void HandleServerMessage(const cJSON* root);
    void HandleToolCall(const cJSON* tool_call);
    bool StartTavilySearch(const std::string& call_id, const std::string& query);
    static void TavilySearchTaskEntry(void* arg);
    void RunTavilySearch(uint32_t generation, const std::string& call_id,
                         const std::string& query, bool schedule_when_idle);
    void SendToolCallUnavailable(const cJSON* tool_call);
    void HandleServerContent(const cJSON* content);
    void HandleAudioPart(const cJSON* part);
    void EmitTranscript(const char* type, const char* state, const char* text);
    void EmitTtsStop();
    void Fail(const std::string& message);
};
#endif
