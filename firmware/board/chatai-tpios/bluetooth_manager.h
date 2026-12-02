#pragma once

#include <cstddef>
#include <cstdint>
#include <esp_err.h>

namespace chatai::bluetooth {

constexpr size_t kMaxDevices = 20;

struct Device {
    char name[32]{};
    char address[18]{};
    char address_type[12]{};
    int8_t rssi = -127;
};

esp_err_t StartScan();
esp_err_t StopScan();
bool IsInitialized();
bool IsReady();
bool IsScanning();
size_t GetDeviceCount();
size_t GetDevices(Device* output, size_t capacity);
int GetLastError();

}  // namespace chatai::bluetooth
