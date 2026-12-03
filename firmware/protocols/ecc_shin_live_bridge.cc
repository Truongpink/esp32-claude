#include "ecc_shin_live_bridge.h"
#include "web_admin_server.h"
#include <new>
#include <cstring>
#include <utility>

namespace {
constexpr size_t kMaxCallsPerEvent = 1;

cJSON* MakeToolError(const char* message, const char* code) {
    cJSON* result = cJSON_CreateObject();
    cJSON_AddStringToObject(result, "status", "error");
    cJSON_AddBoolToObject(result, "retryable", false);
    cJSON_AddStringToObject(result, "code", code);
    cJSON_AddStringToObject(result, "message", message);
    return result;
}

std::string PrintJson(cJSON* root) {
    if (!root) return {};
    char* encoded = cJSON_PrintUnformatted(root);
    if (!encoded) return {};
    std::string result(encoded);
    cJSON_free(encoded);
    return result;
}
} // namespace

EccShinLiveBridge::EccShinLiveBridge(SendCallback send_callback)
    : send_callback_(std::move(send_callback)) {}

EccShinLiveBridge::~EccShinLiveBridge() {
    Stop();
}

bool EccShinLiveBridge::Start() {
    if (!client_.IsConfigured() || !send_callback_) return false;
    if (task_) return true;

    queue_ = xQueueCreate(kQueueDepth, sizeof(WorkItem*));
    stopped_event_ = xEventGroupCreate();
    if (!queue_ || !stopped_event_) {
        if (queue_) vQueueDelete(queue_);
        if (stopped_event_) vEventGroupDelete(stopped_event_);
        queue_ = nullptr;
        stopped_event_ = nullptr;
        return false;
    }

    stopping_ = false;
    generation_ = 0;
    if (xTaskCreate(&EccShinLiveBridge::WorkerTask, "ecc_search", kWorkerStackBytes,
                    this, 3, &task_) != pdPASS) {
        vQueueDelete(queue_);
        vEventGroupDelete(stopped_event_);
        queue_ = nullptr;
        stopped_event_ = nullptr;
        task_ = nullptr;
        return false;
    }
    WebAdminServer::AddGeminiDiagnosticLog("ecc_search_worker_ready",
                                           "ECC Shin Google Search worker is running independently of the audio receive callback.");
    return true;
}

bool EccShinLiveBridge::IsRunning() const {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    return task_ != nullptr && queue_ != nullptr && !stopping_;
}

bool EccShinLiveBridge::Submit(const std::string& tool_call_json) {
    if (tool_call_json.empty() || tool_call_json.size() > kMaxToolCallBytes) return false;
    std::lock_guard<std::mutex> lock(queue_mutex_);
    if (!task_ || !queue_ || stopping_) return false;

    auto* item = new (std::nothrow) WorkItem();
    if (!item) return false;
    item->payload = tool_call_json;
    item->generation = generation_.load();
    if (xQueueSend(queue_, &item, 0) != pdTRUE) {
        delete item;
        return false;
    }
    return true;
}

void EccShinLiveBridge::CancelPending() {
    generation_.fetch_add(1);
}

void EccShinLiveBridge::Stop() {
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        if (!task_) {
            if (queue_) {
                WorkItem* leftover = nullptr;
                while (xQueueReceive(queue_, &leftover, 0) == pdTRUE) delete leftover;
                vQueueDelete(queue_);
                queue_ = nullptr;
            }
            if (stopped_event_) {
                vEventGroupDelete(stopped_event_);
                stopped_event_ = nullptr;
            }
            return;
        }

        stopping_ = true;
        CancelPending();
        WorkItem* stop = nullptr;
        xQueueSend(queue_, &stop, portMAX_DELAY);
    }

    // Wait until the bounded HTTPS request and the worker callback have ended
    // before destroying the owner or its WebSocket send callback.
    xEventGroupWaitBits(stopped_event_, kWorkerStopped, pdTRUE, pdTRUE, portMAX_DELAY);

    std::lock_guard<std::mutex> lock(queue_mutex_);
    task_ = nullptr;
    if (queue_) {
        WorkItem* leftover = nullptr;
        while (xQueueReceive(queue_, &leftover, 0) == pdTRUE) delete leftover;
        vQueueDelete(queue_);
        queue_ = nullptr;
    }
    if (stopped_event_) {
        vEventGroupDelete(stopped_event_);
        stopped_event_ = nullptr;
    }
}

void EccShinLiveBridge::WorkerTask(void* context) {
    auto* self = static_cast<EccShinLiveBridge*>(context);
    for (;;) {
        WorkItem* item = nullptr;
        if (xQueueReceive(self->queue_, &item, portMAX_DELAY) != pdTRUE) continue;
        if (!item) break;

        const uint32_t generation = item->generation;
        if (!self->stopping_ && generation == self->generation_.load())
            self->ProcessToolCall(item->payload, generation);

        delete item;
    }

    xEventGroupSetBits(self->stopped_event_, kWorkerStopped);
    vTaskDelete(nullptr);
}

void EccShinLiveBridge::ProcessToolCall(const std::string& payload, uint32_t generation) {
    cJSON* root = cJSON_ParseWithLength(payload.data(), payload.size());
    const cJSON* calls = root ? cJSON_GetObjectItemCaseSensitive(root, "functionCalls") : nullptr;
    if (!cJSON_IsArray(calls)) {
        if (root) cJSON_Delete(root);
        WebAdminServer::AddGeminiDiagnosticLog("ecc_search_malformed_call",
                                               "Gemini Live sent a malformed ECC function call.");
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
        if (!cJSON_IsString(id) || !cJSON_IsString(name) ||
            !id->valuestring || !name->valuestring) continue;

        ++call_count;
        cJSON* function_response = cJSON_CreateObject();
        cJSON_AddStringToObject(function_response, "id", id->valuestring);
        cJSON_AddStringToObject(function_response, "name", name->valuestring);

        cJSON* result = nullptr;
        if (call_count > kMaxCallsPerEvent) {
            result = MakeToolError("Only one ECC search is allowed in one tool event.", "call_limit");
        } else if (std::string(name->valuestring) != "web_search") {
            result = MakeToolError("This ECC Shin session only enables web_search.", "unsupported_tool");
        } else {
            const cJSON* query = cJSON_IsObject(args)
                ? cJSON_GetObjectItemCaseSensitive(args, "query") : nullptr;
            if (!cJSON_IsString(query) || !query->valuestring ||
                !query->valuestring[0] || std::strlen(query->valuestring) > 400) {
                result = MakeToolError("Search query must contain 1 to 400 characters.", "invalid_query");
            } else {
                WebAdminServer::AddGeminiDiagnosticLog("ecc_search_started",
                                                       "ECC Shin web_search request accepted.");
                result = client_.ExecuteTool("web_search", args);
            }
        }

        if (!result)
            result = MakeToolError("ECC Shin could not produce a search response.", "empty_result");
        cJSON_AddItemToObject(function_response, "response", result);
        cJSON_AddItemToArray(responses, function_response);

        if (generation != generation_.load() || stopping_) break;
    }

    if (generation != generation_.load() || stopping_) {
        cJSON_Delete(message);
        cJSON_Delete(root);
        WebAdminServer::AddGeminiDiagnosticLog("ecc_search_cancelled",
                                               "Discarded ECC search result after cancellation or session close.");
        return;
    }

    if (call_count == 0) {
        cJSON_Delete(message);
        cJSON_Delete(root);
        WebAdminServer::AddGeminiDiagnosticLog("ecc_search_empty_call",
                                               "Gemini Live toolCall contained no valid function calls.");
        return;
    }

    const std::string encoded = PrintJson(message);
    cJSON_Delete(message);
    cJSON_Delete(root);
    if (encoded.empty() || !send_callback_ || !send_callback_(encoded)) {
        WebAdminServer::AddGeminiDiagnosticLog("ecc_search_response_failed",
                                               "Could not return ECC Shin search results to Gemini Live.");
        return;
    }
    WebAdminServer::AddGeminiDiagnosticLog("ecc_search_response_sent",
                                           "ECC Shin search result returned to Gemini Live.");
}

