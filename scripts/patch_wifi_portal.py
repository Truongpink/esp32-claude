#!/usr/bin/env python3
"""Install the ChatAI page into the pinned esp-wifi-connect component before compilation."""
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[1]
UPSTREAM = ROOT / "xiaozhi-src"
SOURCE = ROOT / "firmware" / "board" / "chatai-tpios" / "web_admin.html"


def main() -> None:
    if not SOURCE.is_file():
        raise SystemExit(f"ChatAI Web Admin page not found: {SOURCE}")

    managed = UPSTREAM / "managed_components"
    candidates = []
    if managed.is_dir():
        for source in managed.glob("*/wifi_configuration_ap.cc"):
            manifest = source.parent / "idf_component.yml"
            if not manifest.is_file():
                continue
            metadata = manifest.read_text(encoding="utf-8")
            if "version: 3.3.3" in metadata and "78/esp-wifi-connect" in metadata:
                candidates.append(source)

    if len(candidates) != 1:
        raise SystemExit(
            "Expected exactly one managed 78/esp-wifi-connect v3.3.3 component; "
            f"found {len(candidates)}. No files were changed."
        )

    component = candidates[0].parent

    # Expose a bounded station-mode scan without feeding its SCAN_DONE event
    # into WifiStation's saved-network reconnect queue.
    wifi_station_header = component / "include" / "wifi_station.h"
    wifi_station_source = component / "wifi_station.cc"
    if not wifi_station_header.is_file() or not wifi_station_source.is_file():
        raise SystemExit("Expected wifi_station.h/.cc in the selected esp-wifi-connect component.")

    def replace_once(path: Path, old: str, new: str) -> None:
        current = path.read_text(encoding="utf-8")
        if new in current:
            return
        count = current.count(old)
        if count != 1:
            raise SystemExit(f"Expected exactly one Wi-Fi scan patch anchor in {path}; found {count}.")
        path.write_text(current.replace(old, new, 1), encoding="utf-8")

    # Station-mode saves keep the previous password for an existing SSID as
    # a fallback until the new credential actually connects.
    ssid_manager_header = component / "include" / "ssid_manager.h"
    ssid_manager_source = component / "ssid_manager.cc"
    if not ssid_manager_header.is_file() or not ssid_manager_source.is_file():
        raise SystemExit("Expected ssid_manager.h/.cc in the selected esp-wifi-connect component.")
    replace_once(
        ssid_manager_header,
        "    void AddSsid(const std::string& ssid, const std::string& password, uint8_t channel = 0);\n",
        "    void AddSsid(const std::string& ssid, const std::string& password, uint8_t channel = 0);\n"
        "    void AddSsidCandidate(const std::string& ssid, const std::string& password, uint8_t channel = 0);\n",
    )
    candidate_method = (
        "void SsidManager::AddSsidCandidate(const std::string& ssid, const std::string& password, uint8_t channel) {\n"
        "    auto same = std::find_if(ssid_list_.begin(), ssid_list_.end(),\n"
        "        [&](const SsidItem& item) { return item.ssid == ssid && item.password == password; });\n"
        "    if (same != ssid_list_.end()) {\n"
        "        SsidItem item = *same;\n"
        "        if (channel != 0) item.channel = channel;\n"
        "        ssid_list_.erase(same);\n"
        "        ssid_list_.insert(ssid_list_.begin(), item);\n"
        "        SaveToNvs();\n"
        "        return;\n"
        "    }\n"
        "\n"
        "    if (ssid_list_.size() >= MAX_WIFI_SSID_COUNT) {\n"
        "        auto remove = ssid_list_.end();\n"
        "        for (auto it = ssid_list_.end(); it != ssid_list_.begin();) {\n"
        "            --it;\n"
        "            if (it->ssid != ssid) { remove = it; break; }\n"
        "        }\n"
        "        if (remove == ssid_list_.end()) {\n"
        "            remove = ssid_list_.end();\n"
        "            --remove;\n"
        "        }\n"
        "        ssid_list_.erase(remove);\n"
        "    }\n"
        "    ssid_list_.insert(ssid_list_.begin(), {ssid, password, channel});\n"
        "    SaveToNvs();\n"
        "}\n"
        "\n"
    )
    if candidate_method not in ssid_manager_source.read_text(encoding="utf-8"):
        replace_once(
            ssid_manager_source,
            "void SsidManager::UpdateSsidChannel(const std::string& ssid, uint8_t channel) {\n",
            candidate_method + "void SsidManager::UpdateSsidChannel(const std::string& ssid, uint8_t channel) {\n",
        )

    header_text = wifi_station_header.read_text(encoding="utf-8")
    if "#include <esp_err.h>" not in header_text:
        replace_once(
            wifi_station_header,
            "#include <esp_event.h>\n",
            "#include <esp_event.h>\n#include <esp_err.h>\n",
        )
    replace_once(
        wifi_station_header,
        "    void AddAuth(const std::string &&ssid, const std::string &&password);\n",
        "    void AddAuth(const std::string &&ssid, const std::string &&password);\n"
        "    static esp_err_t ScanAccessPoints(std::vector<wifi_ap_record_t>& records);\n",
    )

    station_text = wifi_station_source.read_text(encoding="utf-8")
    if "#include <atomic>" not in station_text:
        replace_once(
            wifi_station_source,
            "#include <cstring>\n",
            "#include <cstring>\n#include <atomic>\n#include <mutex>\n",
        )
    if "g_admin_wifi_scan_active" not in station_text:
        replace_once(
            wifi_station_source,
            "#define MAX_RECONNECT_COUNT 5\n",
            "#define MAX_RECONNECT_COUNT 5\n"
            "\n"
            "namespace {\n"
            "constexpr EventBits_t kAdminWifiScanDone = BIT3;\n"
            "std::mutex g_admin_wifi_scan_mutex;\n"
            "std::atomic<bool> g_admin_wifi_scan_active{false};\n"
            "EventGroupHandle_t g_admin_wifi_scan_events = nullptr;\n"
            "}\n",
        )

    event_anchor = (
        "    } else if (event_id == WIFI_EVENT_SCAN_DONE) {\n"
        "        xEventGroupSetBits(this_->event_group_, WIFI_EVENT_SCAN_DONE_BIT);\n"
        "        this_->HandleScanResult();\n"
    )
    event_replacement = (
        "    } else if (event_id == WIFI_EVENT_SCAN_DONE) {\n"
        "        if (g_admin_wifi_scan_active.exchange(false)) {\n"
        "            if (g_admin_wifi_scan_events != nullptr) {\n"
        "                xEventGroupSetBits(g_admin_wifi_scan_events, kAdminWifiScanDone);\n"
        "            }\n"
        "            return;\n"
        "        }\n"
        "        xEventGroupSetBits(this_->event_group_, WIFI_EVENT_SCAN_DONE_BIT);\n"
        "        this_->HandleScanResult();\n"
    )
    station_text = wifi_station_source.read_text(encoding="utf-8")
    if event_replacement not in station_text:
        replace_once(wifi_station_source, event_anchor, event_replacement)

    method_anchor = "void WifiStation::StartScan() {\n"
    method = (
        "esp_err_t WifiStation::ScanAccessPoints(std::vector<wifi_ap_record_t>& records) {\n"
        "    std::lock_guard<std::mutex> lock(g_admin_wifi_scan_mutex);\n"
        "    records.clear();\n"
        "\n"
        "    wifi_ap_record_t current_ap{};\n"
        "    if (esp_wifi_sta_get_ap_info(&current_ap) != ESP_OK ||\n"
        "        g_admin_wifi_scan_active.load()) {\n"
        "        return ESP_ERR_INVALID_STATE;\n"
        "    }\n"
        "\n"
        "    if (g_admin_wifi_scan_events == nullptr) {\n"
        "        g_admin_wifi_scan_events = xEventGroupCreate();\n"
        "        if (g_admin_wifi_scan_events == nullptr) return ESP_ERR_NO_MEM;\n"
        "    }\n"
        "    xEventGroupClearBits(g_admin_wifi_scan_events, kAdminWifiScanDone);\n"
        "    g_admin_wifi_scan_active.store(true);\n"
        "\n"
        "    wifi_scan_config_t config{};\n"
        "    config.scan_type = WIFI_SCAN_TYPE_ACTIVE;\n"
        "    config.show_hidden = true;\n"
        "    config.scan_time.active.min = 100;\n"
        "    config.scan_time.active.max = 200;\n"
        "    const esp_err_t start_result = esp_wifi_scan_start(&config, false);\n"
        "    if (start_result != ESP_OK) {\n"
        "        g_admin_wifi_scan_active.store(false);\n"
        "        return start_result;\n"
        "    }\n"
        "\n"
        "    const EventBits_t bits = xEventGroupWaitBits(\n"
        "        g_admin_wifi_scan_events, kAdminWifiScanDone, pdTRUE, pdFALSE,\n"
        "        pdMS_TO_TICKS(8000));\n"
        "    if ((bits & kAdminWifiScanDone) == 0) {\n"
        "        // Keep the external-scan flag set until SCAN_DONE is consumed;\n"
        "        // otherwise the station manager could mistake this for a reconnect scan.\n"
        "        esp_wifi_scan_stop();\n"
        "        return ESP_ERR_TIMEOUT;\n"
        "    }\n"
        "\n"
        "    uint16_t available = 0;\n"
        "    esp_err_t result = esp_wifi_scan_get_ap_num(&available);\n"
        "    if (result != ESP_OK) return result;\n"
        "    uint16_t count = std::min<uint16_t>(available, 20);\n"
        "    if (count == 0) return ESP_OK;\n"
        "\n"
        "    records.resize(count);\n"
        "    result = esp_wifi_scan_get_ap_records(&count, records.data());\n"
        "    if (result != ESP_OK) {\n"
        "        records.clear();\n"
        "        return result;\n"
        "    }\n"
        "    records.resize(count);\n"
        "    std::sort(records.begin(), records.end(), [](const wifi_ap_record_t& left, const wifi_ap_record_t& right) {\n"
        "        return left.rssi > right.rssi;\n"
        "    });\n"
        "    return ESP_OK;\n"
        "}\n"
        "\n"
        "void WifiStation::StartScan() {\n"
    )
    station_text = wifi_station_source.read_text(encoding="utf-8")
    if method not in station_text:
        replace_once(wifi_station_source, method_anchor, method)
    print("Added bounded station-mode Wi-Fi scan with reconnect-event isolation.")

    source_code = candidates[0].read_text(encoding="utf-8")
    required_routes = ('"/scan"', '"/submit"', '"/exit"')
    if "index_html_start" not in source_code or any(route not in source_code for route in required_routes):
        raise SystemExit(
            "The Wi-Fi component does not match the verified v3.3.3 portal layout. "
            "No files were changed."
        )

    destination = component / "assets" / "wifi_configuration.html"
    if not destination.is_file():
        raise SystemExit(f"Expected embedded portal asset not found: {destination}")

    shutil.copyfile(SOURCE, destination)
    print(f"Installed ChatAI Web Admin page into {component.name} (v3.3.3).")
    print("Wi-Fi provisioning handlers (/scan, /submit, /exit) remain unchanged.")

    # Gemini Live authenticates through a query parameter for this WebSocket
    # endpoint. The transport's debug log previously printed the complete path,
    # which would expose that credential when ESP logging is set to DEBUG.
    websocket_sources = []
    for source in managed.glob("*/src/web_socket.cc"):
        component_root = source.parent.parent
        manifest = component_root / "idf_component.yml"
        if manifest.is_file() and "78/esp-ml307" in manifest.read_text(encoding="utf-8"):
            websocket_sources.append(source)

    if len(websocket_sources) != 1:
        raise SystemExit(
            "Expected exactly one managed 78/esp-ml307 WebSocket source; "
            f"found {len(websocket_sources)}. No WebSocket log patch was applied."
        )

    websocket_source = websocket_sources[0]
    websocket_code = websocket_source.read_text(encoding="utf-8")
    old_log = '    ESP_LOGD(TAG, "Connecting to %s://%s:%s%s", protocol.c_str(), host.c_str(), port.c_str(), path.c_str());'
    new_log = (
        '    const size_t query_pos = path.find(\'?\');\\n'
        '    const std::string safe_path = query_pos == std::string::npos ? path : path.substr(0, query_pos) + "?[redacted]";\\n'
        '    ESP_LOGD(TAG, "Connecting to %s://%s:%s%s", protocol.c_str(), host.c_str(), port.c_str(), safe_path.c_str());'
    ).replace("\\n", "\n")
    if new_log not in websocket_code:
        if websocket_code.count(old_log) != 1:
            raise SystemExit(
                "The managed WebSocket logger no longer matches the verified "
                "source anchor. No WebSocket log patch was applied."
            )
        websocket_code = websocket_code.replace(old_log, new_log, 1)
        websocket_source.write_text(websocket_code, encoding="utf-8")
    print(f"Redacted WebSocket query strings in {websocket_source.parent.name} debug logs.")

    websocket_header = websocket_source.parent.parent / "include" / "web_socket.h"
    if not websocket_header.is_file():
        raise SystemExit(f"Expected WebSocket public header not found: {websocket_header}")
    header_code = websocket_header.read_text(encoding="utf-8")
    old_member = "    NetworkError last_error_{};\n"
    new_member = (
        "    NetworkError last_error_{};\n"
        "    NetworkError handshake_error_ = NetworkError::ProtocolError();\n"
    )
    if new_member not in header_code:
        if header_code.count(old_member) != 1:
            raise SystemExit("WebSocket error member anchor changed; no auth-status patch applied.")
        header_code = header_code.replace(old_member, new_member, 1)
        websocket_header.write_text(header_code, encoding="utf-8")

    old_reset = "    handshake_completed_ = false;\n"
    new_reset = "    handshake_completed_ = false;\n    handshake_error_ = NetworkError::ProtocolError();\n"
    if new_reset not in websocket_code:
        if websocket_code.count(old_reset) != 1:
            raise SystemExit("WebSocket handshake reset anchor changed; no auth-status patch applied.")
        websocket_code = websocket_code.replace(old_reset, new_reset, 1)

    old_reject = (
        '                ESP_LOGE(TAG, "WebSocket handshake failed");\n'
        "                // 设置握手失败事件\n"
        "                xEventGroupSetBits(handshake_event_group_, HANDSHAKE_FAILED_BIT);\n"
        "                return;\n"
    )
    new_reject = (
        "                const size_t status_start = handshake_response.find(' ');\n"
        "                if (status_start != std::string::npos && status_start + 4 <= handshake_response.size()) {\n"
        "                    const int status_code = std::atoi(handshake_response.c_str() + status_start + 1);\n"
        "                    handshake_error_ = (status_code == 401 || status_code == 403)\n"
        "                        ? NetworkError::AuthRejected(status_code)\n"
        "                        : NetworkError::ProtocolError(status_code);\n"
        "                }\n"
        '                ESP_LOGE(TAG, "WebSocket handshake failed");\n'
        "                xEventGroupSetBits(handshake_event_group_, HANDSHAKE_FAILED_BIT);\n"
        "                return;\n"
    )
    if new_reject not in websocket_code:
        if websocket_code.count(old_reject) != 1:
            raise SystemExit("WebSocket handshake rejection anchor changed; no auth-status patch applied.")
        websocket_code = websocket_code.replace(old_reject, new_reject, 1)

    old_result = (
        '        auto err = NetworkError::ProtocolError();\n'
        "        if (on_error_) {\n"
        "            on_error_(err);\n"
        "        }\n"
        "        return Fail(err);\n"
    )
    new_result = (
        "        auto err = handshake_error_;\n"
        "        if (on_error_) {\n"
        "            on_error_(err);\n"
        "        }\n"
        "        return Fail(err);\n"
    )
    if new_result not in websocket_code:
        if websocket_code.count(old_result) != 1:
            raise SystemExit("WebSocket handshake result anchor changed; no auth-status patch applied.")
        websocket_code = websocket_code.replace(old_result, new_result, 1)

    websocket_source.write_text(websocket_code, encoding="utf-8")
    print("WebSocket 401/403 handshake responses now report authentication rejection.")


if __name__ == "__main__":
    main()
