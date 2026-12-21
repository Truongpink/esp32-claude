#pragma once

#include <cstdint>
#include <string>

struct GeminiRuntimeStatus {
    std::string phase = "not_started";
    std::string transport = "not_attempted";
    std::string setup = "not_started";
    std::string session = "inactive";
    std::string last_error;
    uint64_t updated_at_ms = 0;
    uint64_t age_ms = 0;
};

class WebAdminServer {
public:
    static void Start();
    static void Stop();
    static void SetGeminiRuntimeStatus(const std::string& phase,
                                       const std::string& transport,
                                       const std::string& setup,
                                       const std::string& session,
                                       const std::string& last_error = "");
    static GeminiRuntimeStatus GetGeminiRuntimeStatus();
    static void AddGeminiDiagnosticLog(const std::string& event, const std::string& detail = "");
    static void AddGeminiChatAssistantText(const std::string& text, bool turn_complete);
};
