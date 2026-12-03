#pragma once
#include <cstdint>
#include <string>
#include <esp_http_client.h>
#include "cJSON.h"

class EccShinClient {
public:
    ~EccShinClient();
    bool IsConfigured() const;
    cJSON* ExecuteTool(const std::string& tool, const cJSON* input);
    bool LoadSessionHandle(std::string& handle);
    bool SaveSessionHandle(const std::string& handle, std::string& failure_reason);
    bool ClearSessionHandle();
    bool ListMemoryEntries(const std::string& type, const std::string& query, int offset,
                           std::string& response, std::string& failure_reason);
    bool DeleteMemoryEntry(const std::string& id, std::string& failure_reason);
    void Reset();
private:
    std::string access_token_;
    int64_t token_expires_at_us_ = 0;
    std::string token_base_url_;
    std::string token_device_id_;
    bool EnsureToken(const std::string& base_url, const std::string& device_id, const std::string& secret);
    bool RequestJson(const std::string& url, esp_http_client_method_t method,
                     const std::string& body, const std::string& bearer,
                     int& status, std::string& response,
                     std::string* failure_reason = nullptr,
                     int timeout_ms = 8000);
    bool PostJson(const std::string& url, const std::string& body,
                  const std::string& bearer, int& status, std::string& response,
                  int timeout_ms = 8000);
    bool SessionRequest(esp_http_client_method_t method, const std::string& body,
                        int& status, std::string& response,
                        std::string* failure_reason = nullptr);
    bool AuthenticatedRequest(const std::string& path, esp_http_client_method_t method,
                              const std::string& body, int& status, std::string& response,
                              std::string& failure_reason);
};
