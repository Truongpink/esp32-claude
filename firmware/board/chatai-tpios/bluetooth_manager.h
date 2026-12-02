#pragma once

#include <cstddef>
#include <cstdint>
#include <esp_err.h>

namespace chatai::bluetooth {

constexpr size_t kMaxDevices = 20;

struct Device {
    char name[64]{};
    char address[18]{};
    char address_type[12]{};
    char service_uuids[112]{};
    char manufacturer_data[49]{};
    int8_t rssi = -127;
    uint16_t appearance = 0;
    uint64_t last_seen_ms = 0;
    bool name_is_complete = false;
    bool has_appearance = false;
    bool manufacturer_data_truncated = false;
};

esp_err_t StartScan();
esp_err_t StopScan();
bool IsInitialized();
bool IsReady();
bool IsScanning();
size_t GetDeviceCount();
size_t GetDevices(Device* output, size_t capacity);
bool GetDeviceAt(size_t index, Device* output);
int GetLastError();

}  // namespace chatai::bluetooth
