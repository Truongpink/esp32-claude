#include "bluetooth_manager.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

#include <esp_log.h>
#include <nimble/nimble_port.h>
#include <nimble/nimble_port_freertos.h>
#include <host/ble_gap.h>
#include <host/ble_hs.h>
#include <host/ble_hs_adv.h>

namespace chatai::bluetooth {
namespace {

constexpr char kTag[] = "ChatAI-BLE";
constexpr int32_t kScanDurationMs = 6000;
constexpr uint16_t kScanInterval = 0x0060;  // 60 ms
constexpr uint16_t kScanWindow = 0x0010;    // 10 ms

std::array<Device, kMaxDevices> g_devices{};
size_t g_device_count = 0;
std::mutex g_devices_mutex;
std::mutex g_init_mutex;
std::mutex g_scan_mutex;
std::atomic<bool> g_initialized{false};
std::atomic<bool> g_host_synced{false};
std::atomic<bool> g_scan_requested{false};
std::atomic<bool> g_scanning{false};
std::atomic<int> g_last_error{0};

void CopyText(char* destination, size_t capacity, const char* source, size_t length) {
    if (destination == nullptr || capacity == 0) return;
    const size_t count = std::min(length, capacity - 1);
    if (source != nullptr && count > 0) std::memcpy(destination, source, count);
    destination[count] = '\0';
}

const char* AddressTypeName(uint8_t type) {
    switch (type) {
        case BLE_ADDR_PUBLIC: return "Public";
        case BLE_ADDR_RANDOM: return "Random";
        case BLE_ADDR_PUBLIC_ID: return "Public ID";
        case BLE_ADDR_RANDOM_ID: return "Random ID";
        default: return "Unknown";
    }
}

void UpdateDevice(const ble_gap_disc_desc& report, const ble_hs_adv_fields* fields) {
    char address[18]{};
    std::snprintf(address, sizeof(address), "%02X:%02X:%02X:%02X:%02X:%02X",
                  report.addr.val[5], report.addr.val[4], report.addr.val[3],
                  report.addr.val[2], report.addr.val[1], report.addr.val[0]);

    std::lock_guard<std::mutex> lock(g_devices_mutex);
    size_t index = g_device_count;
    for (size_t i = 0; i < g_device_count; ++i) {
        if (std::strcmp(g_devices[i].address, address) == 0) {
            index = i;
            break;
        }
    }
    if (index == g_device_count) {
        if (g_device_count >= g_devices.size()) return;
        ++g_device_count;
    }

    Device& device = g_devices[index];
    CopyText(device.address, sizeof(device.address), address, std::strlen(address));
    const char* type_name = AddressTypeName(report.addr.type);
    CopyText(device.address_type, sizeof(device.address_type), type_name, std::strlen(type_name));
    device.rssi = report.rssi;

    if (fields != nullptr && fields->name != nullptr && fields->name_len > 0) {
        CopyText(device.name, sizeof(device.name),
                 reinterpret_cast<const char*>(fields->name), fields->name_len);
    }
}

int GapEventHandler(ble_gap_event* event, void*) {
    if (event == nullptr) return 0;

    switch (event->type) {
        case BLE_GAP_EVENT_DISC: {
            ble_hs_adv_fields fields{};
            const int parsed = ble_hs_adv_parse_fields(
                &fields, event->disc.data, event->disc.length_data);
            UpdateDevice(event->disc, parsed == 0 ? &fields : nullptr);
            break;
        }
        case BLE_GAP_EVENT_DISC_COMPLETE:
            g_scanning.store(false);
            g_scan_requested.store(false);
            if (event->disc_complete.reason != 0) {
                g_last_error.store(event->disc_complete.reason);
                ESP_LOGW(kTag, "BLE scan completed with reason=%d",
                         event->disc_complete.reason);
            } else {
                ESP_LOGI(kTag, "BLE scan completed: %u devices",
                         static_cast<unsigned>(GetDeviceCount()));
            }
            break;
        default:
            break;
    }
    return 0;
}

esp_err_t BeginScan() {
    std::lock_guard<std::mutex> scan_lock(g_scan_mutex);
    if (!g_scan_requested.load()) return ESP_ERR_INVALID_STATE;
    if (!g_host_synced.load()) return ESP_ERR_INVALID_STATE;
    if (g_scanning.load()) return ESP_OK;

    uint8_t own_address_type = 0;
    const int identity_result = ble_hs_id_infer_auto(0, &own_address_type);
    if (identity_result != 0) {
        g_last_error.store(identity_result);
        return ESP_FAIL;
    }

    ble_gap_disc_params parameters{};
    parameters.passive = 1;
    parameters.filter_duplicates = 1;
    parameters.itvl = kScanInterval;
    parameters.window = kScanWindow;

    g_scanning.store(true);
    const int result = ble_gap_disc(own_address_type, kScanDurationMs,
                                    &parameters, GapEventHandler, nullptr);
    if (result != 0) {
        g_scanning.store(false);
        g_last_error.store(result);
        ESP_LOGW(kTag, "Could not start BLE discovery: rc=%d", result);
        return ESP_FAIL;
    }

    g_last_error.store(0);
    ESP_LOGI(kTag, "Passive BLE scan started for %ld ms",
             static_cast<long>(kScanDurationMs));
    return ESP_OK;
}

void OnSync() {
    g_host_synced.store(true);
    ESP_LOGI(kTag, "NimBLE host synchronized");
    if (g_scan_requested.load()) {
        const esp_err_t result = BeginScan();
        if (result != ESP_OK && g_scan_requested.load()) {
            g_scan_requested.store(false);
            g_last_error.store(result);
            ESP_LOGW(kTag, "Deferred BLE scan could not start: %s",
                     esp_err_to_name(result));
        }
    }
}

void OnReset(int reason) {
    g_host_synced.store(false);
    g_scanning.store(false);
    g_scan_requested.store(false);
    g_last_error.store(reason);
    ESP_LOGW(kTag, "NimBLE host reset: reason=%d", reason);
}

void HostTask(void*) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

}  // namespace

esp_err_t StartScan() {
    std::lock_guard<std::mutex> init_lock(g_init_mutex);
    if (g_scan_requested.load() || g_scanning.load()) return ESP_OK;

    {
        std::lock_guard<std::mutex> devices_lock(g_devices_mutex);
        g_devices = {};
        g_device_count = 0;
    }
    g_last_error.store(0);
    g_scan_requested.store(true);

    if (!g_initialized.load()) {
        const esp_err_t result = nimble_port_init();
        if (result != ESP_OK) {
            g_scan_requested.store(false);
            g_last_error.store(result);
            ESP_LOGE(kTag, "NimBLE initialization failed: %s",
                     esp_err_to_name(result));
            return result;
        }
        ble_hs_cfg.reset_cb = OnReset;
        ble_hs_cfg.sync_cb = OnSync;
        g_initialized.store(true);
        nimble_port_freertos_init(HostTask);
        return ESP_OK;
    }

    if (!g_host_synced.load()) return ESP_OK;
    const esp_err_t result = BeginScan();
    if (result != ESP_OK) g_scan_requested.store(false);
    return result;
}

esp_err_t StopScan() {
    std::lock_guard<std::mutex> scan_lock(g_scan_mutex);
    g_scan_requested.store(false);
    if (!g_scanning.load()) return ESP_OK;

    const int result = ble_gap_disc_cancel();
    if (result != 0 && result != BLE_HS_EALREADY) {
        g_last_error.store(result);
        return ESP_FAIL;
    }
    g_scanning.store(false);
    return ESP_OK;
}

bool IsInitialized() { return g_initialized.load(); }
bool IsReady() { return g_host_synced.load(); }
bool IsScanning() { return g_scan_requested.load() || g_scanning.load(); }
int GetLastError() { return g_last_error.load(); }

size_t GetDeviceCount() {
    std::lock_guard<std::mutex> lock(g_devices_mutex);
    return g_device_count;
}

size_t GetDevices(Device* output, size_t capacity) {
    if (output == nullptr || capacity == 0) return 0;
    std::lock_guard<std::mutex> lock(g_devices_mutex);
    const size_t count = std::min(g_device_count, capacity);
    std::copy_n(g_devices.begin(), count, output);
    return count;
}

}  // namespace chatai::bluetooth
