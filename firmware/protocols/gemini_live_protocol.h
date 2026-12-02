#ifndef CHATAI_GEMINI_LIVE_PROTOCOL_H
#define CHATAI_GEMINI_LIVE_PROTOCOL_H
#include "protocol.h"
#include "ecc_shin_client.h"
#include "audio_service.h"
#include <web_socket.h>
#include <cstdint>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <atomic>
#include <mutex>
#include <memory>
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
private:
    static constexpr EventBits_t kSetupComplete = BIT0;
    static constexpr EventBits_t kSetupFailed = BIT1;
    static constexpr EventBits_t kEccWorkerStopped = BIT2;
    struct EccWorkItem { std::string payload; uint32_t generation = 0; bool save_session_handle = false; bool clear_session_handle = false; };
    static constexpr size_t kInputChunkSamples = 320;
    AudioService& audio_service_;
    EccShinClient ecc_shin_client_;
    std::shared_ptr<WebSocket> websocket_;
    EventGroupHandle_t event_group_ = nullptr;
    QueueHandle_t ecc_work_queue_ = nullptr;
    TaskHandle_t ecc_worker_task_ = nullptr;
    std::atomic<uint32_t> ecc_work_generation_{0};
    std::atomic<bool> ecc_worker_busy_{false};
    mutable std::mutex websocket_send_mutex_;
    std::mutex ecc_client_mutex_;
    std::string session_resumption_handle_;
    bool skip_session_resume_once_ = false;
    std::atomic<bool> setup_complete_{false}, listening_{false}, closing_{false};
    std::atomic<bool> channel_open_notified_{false};
    bool output_turn_started_ = false;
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
    bool SendAudioChunk(const int16_t* samples, size_t count);
    bool SendAudioStreamEnd();
    void HandleServerMessage(const cJSON* root);
    void HandleToolCall(const cJSON* tool_call);
    void ProcessToolCallJob(const std::string& payload, uint32_t generation);
    static void EccWorkerTask(void* context);
    bool QueueSessionHandle(const char* handle);
    bool QueueClearSessionHandle();
    void HandleServerContent(const cJSON* content);
    void HandleAudioPart(const cJSON* part);
    void EmitTranscript(const char* type, const char* state, const char* text);
    void EmitTtsStop();
    void Fail(const std::string& message);
};
#endif
