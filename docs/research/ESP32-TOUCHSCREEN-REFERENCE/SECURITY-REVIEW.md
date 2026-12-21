# Security and reliability review — SmartPhoneMini Public

> Đây là ghi nhận rà soát tĩnh trên snapshot được ghim, không phải penetration test. Các phát hiện cần được kiểm tra lại trên commit upstream mới nhất trước khi hành động.

## Findings

### 1. Windows companion server — network exposure

- **VERIFIED (source review trước đó):** `YouTubeServer/server.py` dùng HTTP server đa luồng và listener discovery UDP; các endpoint được khảo sát không thể hiện cơ chế xác thực hoặc giới hạn tốc độ đầy đủ.
- **RISK:** Thiết bị khác trong cùng LAN có thể truy cập các endpoint nếu biết địa chỉ/port; mức độ ảnh hưởng tùy endpoint và môi trường chạy.
- **RECOMMENDATION:** Chỉ chạy trên LAN tin cậy, không port-forward ra Internet, không đặt sau reverse proxy công khai; kiểm tra lại bind address, endpoint và quyền thao tác trước khi dùng.
- **NOT TESTED:** Không thực hiện truy cập trái phép hoặc thử nghiệm khai thác.

### 2. Wi-Fi credential storage

- **VERIFIED (source/config review trước đó):** `wifi_mgr.c` lưu thông tin Wi-Fi qua NVS. Cấu hình mặc định được khảo sát không cho thấy NVS encryption được bật.
- **RISK:** Nếu thiết bị/flash bị truy cập vật lý, mức bảo vệ credential phụ thuộc cấu hình build thực tế và bảo vệ flash.
- **LIMITATION:** Không thể kết luận trạng thái NVS encryption của firmware phát hành chỉ từ `sdkconfig.defaults`; cần kiểm tra sdkconfig cuối cùng và cấu hình secure boot/flash encryption.
- **NOT TESTED:** Không đọc flash hoặc kiểm thử trích xuất credential.

### 3. Cleaner storage job guard

- **VERIFIED (source review trước đó):** `app_cleaner.c` có helper `storage_job_busy()` được ghi nhận trả về hằng `false`.
- **RISK:** Cơ chế bảo vệ khỏi các storage job chạy đồng thời có thể không hoạt động như tên hàm gợi ý.
- **RECOMMENDATION:** Trước khi sửa, lần theo toàn bộ call sites và task ownership để xác định có race thực tế hay không.
- **NOT TESTED:** Chưa tái hiện race hoặc mất dữ liệu.

### 4. Wallpaper replacement atomicity

- **VERIFIED (source review trước đó):** `photo_wall.c` được ghi nhận xóa wallpaper cũ trước khi đổi tên file tạm thành file chính.
- **RISK:** Mất điện hoặc reset giữa các bước có thể làm mất wallpaper cũ trước khi file mới được thay thế.
- **RECOMMENDATION:** Nghiên cứu chiến lược thay thế atomic phù hợp filesystem; không chỉnh sửa trước khi kiểm tra lại logic hiện tại.
- **NOT TESTED:** Chưa mô phỏng mất điện hoặc filesystem corruption.

### 5. SPIFFS mount failure formatting

- **VERIFIED (source review trước đó):** `storage.c` được ghi nhận cấu hình `format_if_mount_failed = true`.
- **RISK:** Lỗi mount có thể dẫn đến format và mất dữ liệu trong phân vùng tương ứng.
- **RECOMMENDATION:** Xác minh mount flags, dữ liệu lưu ở partition nào và UX cảnh báo; cân nhắc chế độ phục hồi có xác nhận thay vì format tự động.
- **NOT TESTED:** Chưa gây lỗi mount hoặc xác minh hành vi format trên thiết bị.

## General controls before future development

- Không expose companion server ra Internet.
- Không commit Wi-Fi password, API key, token hoặc dữ liệu người dùng.
- Rà soát quyền truy cập filesystem và thao tác xóa/format.
- Kiểm tra đồng bộ task và khóa LVGL/storage.
- Có backup/restore plan trước khi thay đổi partition hoặc filesystem.
- Đọc lại license và third-party notices trước khi phân phối.

## Scope and confidence

Các phát hiện trên là kết quả static review đã ghi nhận ở lần khảo sát trước, không phải xác nhận lại từng dòng source trong commit mới bằng lượt kiểm tra hiện tại. Khi tái sử dụng, phải mở file gốc ở commit đang xét và cập nhật trạng thái VERIFIED/RESOLVED/STALE. Không coi mục nào là lỗ hổng đã khai thác được.