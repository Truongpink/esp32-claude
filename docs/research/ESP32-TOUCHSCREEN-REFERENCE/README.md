# ESP32 TOUCHSCREEN REFERENCE

> **Tên định danh tra cứu:** `ESP32 TOUCHSCREEN REFERENCE`  
> **Nguồn gốc:** [Xuandz231/SmartPhoneMini_Public](https://github.com/Xuandz231/SmartPhoneMini_Public)  
> **Mục đích:** Kho nghiên cứu độc lập cho khả năng phát triển một thiết bị ESP32-S3 có màn hình cảm ứng trong tương lai.

## Quy tắc sử dụng

- Đây là **nguồn tham khảo**, không phải kiến trúc đã được duyệt để đưa vào firmware `Truongpink/esp32-claude`.
- Không port, sao chép hoặc thay đổi firmware ESP32 hiện tại chỉ dựa trên tài liệu này.
- Khi cần nghiên cứu tiếp, phải mở repository nguồn và kiểm tra commit mới nhất; đối chiếu với commit đã ghim trong [SOURCE-INFO.md](SOURCE-INFO.md).
- Phân biệt phần mã nguồn Public, phần README chỉ đề cập ở bản Full đóng, và phần chưa có bằng chứng.
- Tôn trọng GPL-3.0, giấy phép thư viện và thông báo bản quyền của nguồn.

## Bắt đầu từ đâu?

| Nhu cầu | Tài liệu |
|---|---|
| Nguồn gốc, commit, cách theo dõi cập nhật | [SOURCE-INFO.md](SOURCE-INFO.md) |
| Cấu trúc phần mềm và luồng khởi động | [ARCHITECTURE.md](ARCHITECTURE.md) |
| Bo mạch, màn hình, cảm ứng và linh kiện | [HARDWARE.md](HARDWARE.md) |
| Trợ lý AI, âm thanh và wake word | [AI-AND-AUDIO.md](AI-AND-AUDIO.md) |
| Danh sách ứng dụng và giới hạn Public/Full | [FEATURES.md](FEATURES.md) |
| Rủi ro bảo mật và kỹ thuật | [SECURITY-REVIEW.md](SECURITY-REVIEW.md) |
| Lịch sử cập nhật hồ sơ | [CHANGELOG.md](CHANGELOG.md) |

## Cách gọi lại nguồn trong cuộc trò chuyện

Chỉ cần nói một trong các câu sau:

- **“Mở nguồn ESP32 TOUCHSCREEN REFERENCE.”**
- “Nghiên cứu lại SmartPhoneMini.”
- “Kiểm tra repo ESP32 màn hình cảm ứng đã lưu.”
- “So sánh phiên bản mới của SmartPhoneMini với bản đã lưu.”

Khi nhận yêu cầu, hãy đọc thư mục này, truy cập repo gốc, kiểm tra HEAD/commit mới nhất, rồi báo rõ thay đổi nào đã xác minh. Không suy đoán rằng tính năng Full đã có trong mã nguồn Public.

## Trạng thái hồ sơ ban đầu

- **VERIFIED:** Repository nguồn là dự án ESP-IDF cho ESP32-S3; README mô tả thiết bị dạng mini-smartphone có màn hình cảm ứng và nhiều ứng dụng.
- **VERIFIED:** Bản Public có mã nguồn Lite; README phân biệt một số tính năng Full là firmware đóng.
- **VERIFIED:** Commit nguồn được ghim ban đầu: `dbb78f33cc21ff42ca92b2852fc0933866294c43`.
- **NOT TESTED:** Không build, nạp firmware hoặc thử phần cứng trong quá trình tạo hồ sơ này.
- **NOT APPROVED FOR PORTING:** Không thay đổi firmware hiện tại của ChatAI TPIOS.

## Phạm vi cập nhật

Khi upstream thay đổi, cập nhật SOURCE-INFO và CHANGELOG trước; sau đó chỉ sửa các tài liệu kỹ thuật bị ảnh hưởng bởi diff thực tế. Giữ lại commit cũ để có thể so sánh lịch sử.