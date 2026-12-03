#pragma once

#include "ecc_shin_client.h"
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <freertos/event_groups.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>

class EccShinLiveBridge {
public:
    using SendCallback = std::function<bool(const std::string&)>;

    explicit EccShinLiveBridge(SendCallback send_callback);
    ~EccShinLiveBridge();

    EccShinLiveBridge(const EccShinLiveBridge&) = delete;
    EccShinLiveBridge& operator=(const EccShinLiveBridge&) = delete;

    bool Start();
    bool IsRunning() const;
    bool Submit(const std::string& tool_call_json);
    void CancelPending();
    void Stop();

private:
    struct WorkItem {
        std::string payload;
        uint32_t generation = 0;
    };

    static void WorkerTask(void* context);
    void ProcessToolCall(const std::string& payload, uint32_t generation);

    static constexpr EventBits_t kWorkerStopped = BIT0;
    static constexpr size_t kQueueDepth = 2;
    static constexpr size_t kMaxToolCallBytes = 8192;
    static constexpr uint32_t kWorkerStackBytes = 8192;

    EccShinClient client_;
    SendCallback send_callback_;
    mutable std::mutex queue_mutex_;
    QueueHandle_t queue_ = nullptr;
    TaskHandle_t task_ = nullptr;
    EventGroupHandle_t stopped_event_ = nullptr;
    std::atomic<uint32_t> generation_{0};
    std::atomic<bool> stopping_{false};
};
