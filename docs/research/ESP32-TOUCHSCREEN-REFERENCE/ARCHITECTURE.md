# Architecture — SmartPhoneMini Public

## Tổng quan

**VERIFIED — source snapshot:** Đây là firmware ESP32-S3 sử dụng ESP-IDF, FreeRTOS và LVGL cho giao diện cảm ứng. Kiến trúc có thể chia thành các lớp:

1. **Board / hardware abstraction:** khởi tạo màn hình, touch, audio codec, SD, GPIO và các ngoại vi.
2. **System services:** Wi-Fi, lưu trữ, audio, phát nhạc/media, trợ lý Xiaozhi và kết nối dịch vụ phụ trợ.
3. **Application manager:** quản lý vòng đời ứng dụng và chuyển đổi màn hình.
4. **UI:** home, lock screen, control center, status bar, idle screen, theme và các app LVGL.
5. **External companion:** một số luồng media cần chương trình chạy trên Windows PC cùng mạng LAN.

## Các vị trí source quan trọng

| Khu vực | Vai trò đã nhận diện |
|---|---|
| `main/` | Entry point và điều phối firmware |
| `main/ui/app_mgr.c` | Quản lý vòng đời app |
| `main/ui/home.c` | Màn hình chính |
| `main/ui/lockscreen.c` | Màn hình khóa |
| `main/ui/ctrlcenter.c` | Trung tâm điều khiển |
| `main/ui/statusbar.c` | Thanh trạng thái |
| `main/ui/idle.c` | Giao diện idle |
| `main/ui/theme.c` | Theme |
| `main/sys/` | Các dịch vụ hệ thống |
| `components/board/` | Board support và cấu hình phần cứng |
| `components/nano_j2me/` | Runtime J2ME; phần thư viện chính có binary dựng sẵn |
| `YouTubeServer/` | Companion server trên PC cho media |

## Khởi động — luồng tổng quát đã ghi nhận

README và source được khảo sát cho thấy trình tự tổng quát gồm khởi tạo phần cứng, NVS/settings, audio, LVGL, đồng bộ thời gian, Wi-Fi, mount SPIFFS tại `/data`, wallpaper, SD card, rồi khởi tạo các dịch vụ/app liên quan. Đây là mô tả kiến trúc tổng quát, không phải bảo đảm mọi nhánh khởi động luôn chạy đúng thứ tự trong mọi cấu hình.

## UI và vòng đời ứng dụng

- LVGL đảm nhiệm giao diện đồ họa.
- App manager quản lý app đang hoạt động và chuyển đổi giữa các màn hình.
- Khi phát triển tiếp, cần kiểm tra rõ quy tắc tạo/hủy app, quyền sở hữu widget/timer/event callback và tài nguyên dùng chung.
- Các tác vụ nền không nên thao tác trực tiếp LVGL tùy tiện; cần theo đúng cơ chế khóa/đồng bộ LVGL và callback an toàn mà source hiện hành quy định.
- Chưa có kiểm thử stress hoặc đo bộ nhớ để xác nhận độ ổn định của vòng đời app.

## Build system và thư viện

- README ghi ESP-IDF 5.4.x; `dependencies.lock` ghi các dependency cụ thể. Kiểm tra lại manifest/lockfile ở commit mới trước khi chọn toolchain.
- Các thành phần đã nhận diện gồm LVGL 9.6.1, ESP LVGL Port 2.9.3, ESP-SR 2.4.7 và các gói audio codec/codec device tương ứng trong lockfile.
- Không tự nâng phiên bản dependency chỉ dựa trên số phiên bản mới hơn; phải kiểm tra API, memory footprint và tương thích target.

## Phụ thuộc máy tính ngoài thiết bị

Luồng YouTube trong README yêu cầu Windows PC chạy companion server và cùng Wi-Fi với ESP32. Vì vậy không được mô tả YouTube như chức năng hoàn toàn độc lập trên ESP32.

## Ranh giới áp dụng với dự án ChatAI TPIOS

Tài liệu này chỉ dùng làm tư liệu thiết kế cho một thiết bị cảm ứng tương lai. Không lấy kiến trúc LVGL/app manager hoặc cấu hình phần cứng của dự án này để thay thế kiến trúc OLED/firmware đang chạy của `Truongpink/esp32-claude`. Mọi quyết định port phải bắt đầu bằng việc xác định chính xác board, display, touch controller, pin map, RAM/PSRAM, flash layout và audio hardware của bộ kit mới.