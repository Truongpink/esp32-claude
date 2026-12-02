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
                     std::string* failure_reason = nullptr);
    bool PostJson(const std::string& url, const std::string& body,
                  const std::string& bearer, int& status, std::string& response);
    bool SessionRequest(esp_http_client_method_t method, const std::string& body,
                        int& status, std::string& response,
                        std::string* failure_reason = nullptr);
};
