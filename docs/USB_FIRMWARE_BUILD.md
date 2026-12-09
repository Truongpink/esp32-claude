# ChatAI TPIOS — Quy trình tạo USB factory BIN

## 1. Mốc chuẩn đã xác nhận

**Mốc tham chiếu:** `ChatAI-TPIOS-68-USB.bin` (firmware version 68).

- **USER-REPORTED:** Người dùng xác nhận GitHub Actions build thành công, cài file USB BIN lên ESP32-S3 thành công và sau đó lấy được status JSON từ thiết bị.
- **VERIFIED (source):** Workflow ở giai đoạn tạo bản 68 dùng ESP-IDF CI container phiên bản `v6.1`, target `esp32s3`, chạy `idf.py merge-bin` sau khi build.
- **VERIFIED (source):** File `merged-binary.bin` được sao chép thành `ChatAI-TPIOS-68-USB.bin`.
- **NOT TESTED HERE:** Không có checksum hoặc byte dump của file BIN 68 trong tài liệu source hiện tại để chứng minh tái tạo byte-for-byte. Không tự ghi kích thước hoặc SHA-256 khi chưa lấy trực tiếp từ Release asset.

Mốc 68 thay thế mốc USB 16 làm chuẩn tham chiếu cho các lần tạo USB BIN sau này.

## 2. Phân biệt các loại firmware

| Loại | Tên mẫu | Mục đích |
|---|---|---|
| USB factory image | `ChatAI-TPIOS-N-USB.bin` | Một file merged image, flash lần đầu tại offset `0x0` |
| OTA application BIN | `chatai-tpios-N.bin` | Chỉ chứa ứng dụng, ghi vào OTA slot đang inactive |
| OTA package | `chatai-tpios-N.zip` | ZIP không nén chứa đúng một OTA application BIN để Web Admin giải nén và upload |

USB factory BIN không được dùng thay cho OTA BIN. OTA ZIP không phải file USB factory.

## 3. Môi trường và đầu vào

Quy trình đã dùng ở mốc 68:

- Board: ESP32-S3 N16R8, Flash 16 MB.
- ESP-IDF CI action: `espressif/esp-idf-ci-action@v1`.
- ESP-IDF: `v6.1`.
- Target: `esp32s3`.
- Project build directory: `xiaozhi-src`.
- Build output directory: `xiaozhi-src/build`.
- Manifest địa chỉ flash: `xiaozhi-src/build/flash_args`.
- Merged output từ ESP-IDF: `xiaozhi-src/build/merged-binary.bin`.

Không chạy `esptool merge-bin` trên runner host nếu esptool chỉ được cài trong ESP-IDF container. Lệnh merge phải chạy bên trong đúng container/môi trường ESP-IDF.

## 4. Trình tự tạo USB BIN theo mốc 68

### Bước 1 — Chuẩn bị source

Chạy bước chuẩn bị source và overlay như workflow:

```bash
python3 scripts/prepare_upstream.py
```

### Bước 2 — Build firmware và tạo merged image trong ESP-IDF 6.1 container

Workflow gọi ESP-IDF CI action với `esp_idf_version: v6.1`, `target: esp32s3`, `path: xiaozhi-src`.

Chuỗi lệnh build ở workflow mốc 68:

```bash
ccache -z &&
idf.py -DCHATAI_FIRMWARE_VERSION=68 reconfigure &&
python3 ../scripts/patch_wifi_portal.py &&
idf.py -DCHATAI_FIRMWARE_VERSION=68 build &&
idf.py -DCHATAI_FIRMWARE_VERSION=68 size &&
idf.py -DCHATAI_FIRMWARE_VERSION=68 size-components &&
ccache -s &&
idf.py merge-bin
```

Khi tạo phiên bản mới, thay `68` bằng version do workflow cấp. Không hard-code version 68 vào workflow dùng lâu dài.

Lệnh quan trọng tạo USB image:

```bash
idf.py merge-bin
```

Lệnh này phải chạy trong thư mục project `xiaozhi-src` của container ESP-IDF. ESP-IDF sử dụng cấu hình build và `flash_args` được sinh ra cho chính lần build đó; không tự viết lại offset dựa trên một partition table cũ.

### Bước 3 — Lấy merged image và đặt tên chuẩn

Sau khi container hoàn tất, trên runner lấy file:

```text
xiaozhi-src/build/merged-binary.bin
```

Sao chép, không chỉnh sửa nội dung, sang tên USB phát hành:

```bash
cp xiaozhi-src/build/merged-binary.bin \
  xiaozhi-src/build/ChatAI-TPIOS-68-USB.bin
```

Với phiên bản khác, thay `68` bằng version tương ứng.

### Bước 4 — Kiểm tra đầu ra

Tối thiểu kiểm tra:

```bash
test -s xiaozhi-src/build/merged-binary.bin
test -s xiaozhi-src/build/ChatAI-TPIOS-68-USB.bin
cmp xiaozhi-src/build/merged-binary.bin \
    xiaozhi-src/build/ChatAI-TPIOS-68-USB.bin
stat -c%s xiaozhi-src/build/ChatAI-TPIOS-68-USB.bin
sha256sum xiaozhi-src/build/ChatAI-TPIOS-68-USB.bin
```

Kiểm tra manifest `flash_args` và partition table được build cùng source. Các offset bắt buộc đã được workflow mốc 68 kiểm tra sự hiện diện gồm:

- `0x0` — bootloader.
- `0x8000` — partition table.
- `0xD000` — OTA metadata.
- `0x20000` — OTA0 application.
- `0x800000` — assets segment.

Workflow mốc 68 còn kiểm tra merged image không vượt 16 MB, file có image magic `0xE9` ở offset `0x0` và `0x20000`, và file dài hơn `0x800000`.

Lưu ý: kiểm tra offset có mặt trong `flash_args` và kiểm tra image magic là kiểm tra cấu trúc cơ bản, không thay thế việc đối chiếu toàn bộ segment với partition table và không chứng minh byte-for-byte tương đương giữa hai lần build.

## 5. Partition layout tham chiếu

Source partition CSV hiện tại trong repository là `firmware/partitions/chatai-tpios-16m.csv`:

| Partition | Offset | Size |
|---|---:|---:|
| nvs | `0x9000` | `0x4000` |
| otadata | `0xD000` | `0x2000` |
| phy_init | `0xF000` | `0x1000` |
| ota_0 | `0x20000` | `0x380000` |
| ota_1 | `0x3A0000` | `0x380000` |
| memory | `0x720000` | `0x0E0000` |
| assets | `0x800000` | `8M` |

Runtime status JSON người dùng cung cấp sau khi cài bản 68 cũng báo OTA0 tại `0x20000`, kích thước `0x380000`; OTA1 tại `0x3A0000`, kích thước `0x380000`; NVS, otadata và phy_init khớp các địa chỉ nêu trên.

Luôn kiểm tra CSV và manifest của chính source/build sắp phát hành. Nếu partition layout thay đổi, tài liệu này phải được cập nhật trước khi dùng quy trình cũ.

## 6. Ảnh hưởng dữ liệu khi flash một merged BIN

Một merged BIN là ảnh liên tục bắt đầu tại `0x0`. Các khoảng trống giữa những segment được merge được điền bằng byte `0xFF`. Vì vậy, flash một file merged BIN có thể ghi đè vùng NVS, PHY-init, PromptStore hoặc dữ liệu khác nằm trong các khoảng trống thuộc phạm vi image.

- Không coi USB merged BIN là phương án bảo toàn NVS.
- Wi-Fi credentials, prompt và cấu hình lưu trong các vùng bị ghi có thể mất.
- Không tự động chạy `erase_flash`; quy trình mốc 68 không cần thêm thao tác erase toàn chip.
- Không khẳng định vùng memory/assets được giữ nguyên nếu merged image có segment tại các vùng đó.
- Sao lưu hoặc chuẩn bị cấu hình lại thiết bị trước khi factory flash.

USB BIN là công cụ cài đặt/factory image; các lần cập nhật thường ngày nên dùng OTA ZIP qua Web Admin.

## 7. Lỗi thường gặp và cách tránh

### `esptool: command not found`

Nguyên nhân: gọi esptool ở runner host trong khi công cụ nằm trong ESP-IDF container.

Cách tránh: gọi `idf.py merge-bin` trong chính ESP-IDF CI action, sau đó chỉ copy `merged-binary.bin` ở runner host.

### Sai offset hoặc dùng nhầm partition table

Nguyên nhân: hard-code offset từ một build/board khác.

Cách tránh: dùng `flash_args` và partition CSV được tạo/đóng gói từ cùng source build. Dừng phát hành nếu manifest và partition table không khớp.

### Thiếu assets

Kiểm tra manifest có segment assets tại offset `0x800000`, file merged image có độ dài vượt offset đó và xác minh segment assets thực tế được tạo ra. Chỉ kiểm tra file lớn hơn `0x800000` không đủ để xác minh toàn bộ nội dung assets.

### Nhầm OTA BIN với USB BIN

- OTA BIN là `xiaozhi-src/build/xiaozhi.bin` được đóng gói thành `chatai-tpios-N.bin`.
- USB BIN là bản sao nguyên byte của `merged-binary.bin`, tên `ChatAI-TPIOS-N-USB.bin`.

Không đổi tên OTA BIN thành USB BIN.

## 8. Phát hành và cài đặt

1. Tạo USB BIN theo các bước trên trong workflow/phiên build riêng.
2. Phát hành với tên `ChatAI-TPIOS-N-USB.bin`.
3. Dùng công cụ flash hỗ trợ file merged BIN, ghi image tại offset `0x0`.
4. Khởi động lại board và kiểm tra version, Wi-Fi, running partition, boot partition, OTA state và các tính năng chính.
5. Sau khi factory install, dùng OTA ZIP cho các lần cập nhật tiếp theo.

## 9. Quy tắc bảo trì workflow

- Workflow build thường ngày chỉ build firmware OTA, tạo OTA ZIP và upload artifact như workflow ổn định trước khi tích hợp USB.
- Không chạy `idf.py merge-bin`, không tạo/publish USB BIN trong workflow OTA thường ngày.
- Giữ quy trình USB này trong tài liệu độc lập để có thể chạy lại có chủ đích khi cần factory image.
- Không sửa partition table, source firmware, OTA ZIP hoặc các chức năng runtime chỉ để tách bước USB.
- Không tự chạy GitHub Actions, build, flash hoặc OTA nếu người dùng chưa cho phép rõ ràng.

## 10. Lịch sử và bằng chứng

- USB reference: `ChatAI-TPIOS-68-USB.bin`.
- Quy trình source-level ở mốc 68: ESP-IDF 6.1 container → build → `idf.py merge-bin` → copy `merged-binary.bin` → đặt tên USB BIN.
- Người dùng xác nhận build và cài USB BIN 68 thành công.
- Workflow OTA-only trước khi thêm USB factory packaging được lưu ở commit `86b155594cc7fa431837a3e96a0f4f2f4b459cf6`; GitHub Actions run `48251308717` (run #100) hoàn tất với conclusion `success`.
- Chưa có checksum được xác minh của USB BIN 68 trong tài liệu này. Khi lấy được asset gốc, bổ sung dung lượng và SHA-256 thực tế, không tự suy đoán.
