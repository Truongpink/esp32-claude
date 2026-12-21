# Hardware reference — SmartPhoneMini Public

## Cấu hình phần cứng được nhận diện

| Thành phần | Cấu hình / model | Trạng thái |
|---|---|---|
| MCU | ESP32-S3 | VERIFIED |
| Flash / PSRAM | N16R8 (16 MB Flash / 8 MB PSRAM) | VERIFIED trong cấu hình mục tiêu đã khảo sát |
| LCD | ILI9341, 240×320 | VERIFIED trong cấu hình source |
| Touch | FT6336 | VERIFIED trong cấu hình source |
| Audio codec | ES8311 | VERIFIED trong cấu hình source |
| Storage tháo rời | microSD | VERIFIED |
| LED | WS2812 RGB | VERIFIED |
| Đo pin | ADC battery measurement | VERIFIED trong source |
| Audio interface | I2S | VERIFIED trong source |

**Lưu ý:** Bảng này mô tả cấu hình dự án nguồn, không xác nhận rằng một bộ kit bất kỳ đang bán trên thị trường có cùng pinout hoặc cùng linh kiện.

## Partition layout

Snapshot được khảo sát mô tả:
- NVS khoảng 24 KB.
- PHY init khoảng 4 KB.
- Factory app khoảng 6 MB.
- SPIFFS chiếm phần dung lượng còn lại, xấp xỉ 9.94 MB.

Phải đọc lại `partitions.csv` ở upstream mới nhất trước khi dùng làm cơ sở thiết kế. Không sao chép partition table vào board khác nếu chưa kiểm tra bootloader, OTA, filesystem, NVS và dung lượng firmware.

## Các điểm phải xác minh khi mua kit cảm ứng

1. Đúng module ESP32-S3; dung lượng Flash và PSRAM thực tế.
2. LCD: kích thước, độ phân giải, driver IC, giao tiếp SPI/RGB, tốc độ refresh và chân reset/backlight.
3. Touch: controller, giao tiếp I2C, INT/RST và tọa độ/rotation.
4. Audio: codec, microphone, amplifier, speaker, I2S pins và nguồn analog.
5. SD card: bus SPI/SDMMC, chân CS/CLK/MISO/MOSI hoặc pin SDMMC, mức điện áp.
6. Pin: mạch sạc, fuel gauge nếu có, ADC divider và hiệu chuẩn.
7. Nguồn: dòng đỉnh khi bật LCD/backlight, Wi-Fi, speaker và SD cùng lúc.
8. Cơ khí: kích thước màn, connector, anten Wi-Fi và khả năng tản nhiệt.

## Không áp dụng vào board hiện tại

Board OLED monochrome hiện tại của ChatAI TPIOS là một cấu hình phần cứng khác. Không thay display driver, pin mapping, partition hay cấu hình board của firmware hiện tại theo tài liệu này.