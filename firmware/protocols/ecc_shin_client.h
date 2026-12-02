#pragma once
#include <cstdint>
#include <string>
#include "cJSON.h"
class EccShinClient {
public:
    ~EccShinClient();
    bool IsConfigured() const;
    cJSON* ExecuteTool(const std::string& tool, const cJSON* input);
    void Reset();
private:
    std::string access_token_;
    int64_t token_expires_at_us_ = 0;
    std::string token_base_url_;
    std::string token_device_id_;
    bool EnsureToken(const std::string& base_url, const std::string& device_id, const std::string& secret);
    bool PostJson(const std::string& url, const std::string& body, const std::string& bearer, int& status, std::string& response);
};
