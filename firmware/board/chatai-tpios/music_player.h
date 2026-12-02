#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace chatai::music {

struct TrackView {
    std::string title;
    std::string artist;
    std::string license;
};

struct ConfigView {
    std::string provider;
    std::string api_url;
    std::string search_url;
    std::string auth_header;
    std::string auth_prefix;
    bool api_key_configured = false;
};

struct StatusView {
    std::string api_state;
    std::string state;
    std::string title;
    std::string artist;
    std::string mode;
    std::string error;
    size_t queue_size = 0;
    size_t current_index = 0;
};

void Initialize();
bool GetConfig(ConfigView& config);
bool SetProvider(const std::string& provider, std::string& error);
bool Configure(const std::string& api_url,
               const std::string& search_url,
               const std::string& api_key,
               const std::string& auth_header,
               const std::string& auth_prefix,
               bool clear_api_key,
               std::string& error);
bool Test(std::string& api_state, std::string& error);
bool Search(const std::string& query, std::vector<TrackView>& tracks, std::string& error);
bool Play(size_t index, std::string& error);
bool Pause(std::string& error);
bool Resume(std::string& error);
bool Stop(std::string& error);
bool Next(std::string& error);
bool Previous(std::string& error);
bool SetMode(const std::string& mode, std::string& error);
void GetStatus(StatusView& status);

} // namespace chatai::music
