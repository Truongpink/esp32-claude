#include "bluetooth_manager.h"
#include "sdkconfig.h"
#if defined(CONFIG_BT_ENABLED) && CONFIG_BT_ENABLED && defined(CONFIG_BT_NIMBLE_ENABLED) && CONFIG_BT_NIMBLE_ENABLED

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

#include <esp_log.h>
#include <esp_timer.h>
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

void AppendServiceUuid(Device& device, const char* uuid) {
    const size_t used = std::strlen(device.service_uuids);
    if (used >= sizeof(device.service_uuids) - 1) return;
    if (used > 0 && std::strstr(device.service_uuids, uuid) != nullptr) return;
    std::snprintf(device.service_uuids + used, sizeof(device.service_uuids) - used,
                  "%s%s", used ? ", " : "", uuid);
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
    device.last_seen_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);

    if (fields == nullptr) return;

    if (fields->name != nullptr && fields->name_len > 0 &&
        (device.name[0] == '\0' || !device.name_is_complete || fields->name_is_complete)) {
        CopyText(device.name, sizeof(device.name),
                 reinterpret_cast<const char*>(fields->name), fields->name_len);
        device.name_is_complete = fields->name_is_complete;
    }

    char uuid[40]{};
    size_t uuid_count = 0;
    for (uint8_t i = 0; i < fields->num_uuids16 && uuid_count < 3; ++i, ++uuid_count) {
        std::snprintf(uuid, sizeof(uuid), "0x%04X", fields->uuids16[i].value);
        AppendServiceUuid(device, uuid);
    }
    for (uint8_t i = 0; i < fields->num_uuids32 && uuid_count < 3; ++i, ++uuid_count) {
        std::snprintf(uuid, sizeof(uuid), "0x%08lX",
                      static_cast<unsigned long>(fields->uuids32[i].value));
        AppendServiceUuid(device, uuid);
    }
    for (uint8_t i = 0; i < fields->num_uuids128 && uuid_count < 3; ++i, ++uuid_count) {
        const uint8_t* value = fields->uuids128[i].value;
        std::snprintf(uuid, sizeof(uuid),
                      "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                      value[15], value[14], value[13], value[12],
                      value[11], value[10], value[9], value[8],
                      value[7], value[6], value[5], value[4],
                      value[3], value[2], value[1], value[0]);
        AppendServiceUuid(device, uuid);
    }

    if (fields->mfg_data != nullptr && fields->mfg_data_len > 0) {
        const size_t count = std::min(static_cast<size_t>(fields->mfg_data_len), size_t{16});
        size_t used = 0;
        for (size_t i = 0; i < count && used < sizeof(device.manufacturer_data) - 1; ++i) {
            const int written = std::snprintf(device.manufacturer_data + used,
                sizeof(device.manufacturer_data) - used, "%s%02X", i ? " " : "",
                fields->mfg_data[i]);
            if (written <= 0) break;
            used += static_cast<size_t>(written);
        }
        device.manufacturer_data_truncated = fields->mfg_data_len > count;
    }

    if (fields->appearance_is_present) {
        device.appearance = fields->appearance;
        device.has_appearance = true;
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
    // Active scan receives optional Scan Response data (often where the name is advertised).
    // Duplicate reports are merged by address in UpdateDevice(), not discarded by NimBLE.
    parameters.passive = 0;
    parameters.filter_duplicates = 0;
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
    ESP_LOGI(kTag, "Active BLE scan started for %ld ms",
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
    // Keep the scan marked active until BLE_GAP_EVENT_DISC_COMPLETE arrives.
    // This prevents a second scan from starting while NimBLE is still cancelling
    // the previous one.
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

bool GetDeviceAt(size_t index, Device* output) {
    if (output == nullptr) return false;
    std::lock_guard<std::mutex> lock(g_devices_mutex);
    if (index >= g_device_count) return false;
    *output = g_devices[index];
    return true;
}

}  // namespace chatai::bluetooth

#else
// Bluetooth is disabled in this firmware build. Keep this interface so the
// Web Admin and a future opt-in build can retain a stable integration point.
namespace chatai::bluetooth {
esp_err_t StartScan() { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t StopScan() { return ESP_ERR_NOT_SUPPORTED; }
bool IsInitialized() { return false; }
bool IsReady() { return false; }
bool IsScanning() { return false; }
size_t GetDeviceCount() { return 0; }
size_t GetDevices(Device*, size_t) { return 0; }
bool GetDeviceAt(size_t, Device*) { return false; }
int GetLastError() { return ESP_ERR_NOT_SUPPORTED; }
}  // namespace chatai::bluetooth
#endif  // Bluetooth build guard
