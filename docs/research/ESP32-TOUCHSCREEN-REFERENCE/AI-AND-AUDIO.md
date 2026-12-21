# AI and audio — SmartPhoneMini Public

## Trợ lý trong bản Public

**VERIFIED:** Source Public được khảo sát tích hợp trợ lý Xiaozhi. Không có bằng chứng trong snapshot Public cho thấy Gemini Live đã được triển khai trong mã nguồn công khai.

README phân biệt Gemini thuộc nhóm tính năng Full/đóng mã nguồn. Vì vậy:
- Không ghi Gemini là tính năng đã có trong Public.
- Không suy diễn protocol, model, API key flow hoặc implementation Gemini từ quảng bá Full.
- Khi upstream cập nhật, kiểm tra code và commit mới trước khi đổi kết luận.

## Audio pipeline — khái quát

Các thành phần được nhận diện trong source:
- Codec ES8311 và giao tiếp I2S.
- Luồng audio mono, 16 kHz ở phía microphone theo cấu hình đã khảo sát.
- Nén/giải mã Opus trong luồng hội thoại.
- WebSocket/TLS để giao tiếp với dịch vụ Xiaozhi.
- ESP-SR wake word với các model/phrase được cấu hình trong dự án.

Các chi tiết về sample rate, frame duration, buffer, codec settings và task priority phải được xác minh lại trong source trước khi tái sử dụng; không lấy thông số tổng quát ở đây làm hợp đồng API.

## Các file/service đáng xem

- `main/sys/audio.c` — audio service.
- `main/sys/xiaozhi.c` — kết nối và xử lý trợ lý Xiaozhi.
- `main/sys/wakeword.c` — wake-word.
- `main/sys/wifi_mgr.c` — quản lý Wi-Fi.
- `main/sys/storage.c`, `sdcard.c`, `sdstore.c` — lưu trữ.
- `main/sys/player.c`, `media.c` — playback/media.
- `main/sys/ytclient.c` — kết nối YouTube companion server.
- `main/apps/app_assistant.c` — giao diện app trợ lý.

## Gợi ý nghiên cứu khi có kit mới

- Tách audio capture, wake-word, transport, session state và UI thành các phần có hợp đồng rõ ràng.
- Đo PSRAM/heap, stack high-water mark, audio latency và underrun/overrun trước khi thêm nhiều app.
- Xác định rõ quyền sở hữu I2S/codec nếu nhiều tính năng cùng phát/thu âm.
- Kiểm tra reconnect, mất Wi-Fi, timeout, đóng session và giải phóng task/buffer.
- Nếu muốn dùng Gemini Live, nghiên cứu tài liệu chính thức Gemini Live API riêng; không coi implementation Xiaozhi là tương thích trực tiếp.

## Phân loại bằng chứng

- **VERIFIED:** Xiaozhi là trợ lý trong mã nguồn Public được khảo sát.
- **VERIFIED:** README đánh dấu Gemini ở nhóm Full đóng mã nguồn.
- **NOT VERIFIED:** Không có mã nguồn Full để kiểm tra cách Gemini được triển khai.
- **NOT TESTED:** Không chạy audio hoặc thử hội thoại trên phần cứng.