# Changelog — ESP32 TOUCHSCREEN REFERENCE

## 2026-12-21 — Initial research record

- Tạo hồ sơ tham khảo cho `Xuandz231/SmartPhoneMini_Public`.
- Ghim upstream snapshot: `dbb78f33cc21ff42ca92b2852fc0933866294c43`.
- Ghi nhận kiến trúc ESP32-S3 + ESP-IDF + LVGL, cấu hình LCD cảm ứng và audio, app inventory, Xiaozhi assistant, Windows YouTube companion server.
- Tách rõ tính năng Public/Lite và các tính năng Full đóng mã nguồn theo README.
- Ghi nhận các điểm cần chú ý về network exposure, credential storage, storage job guard, wallpaper replacement và SPIFFS mount behavior.
- Không sao chép mã nguồn upstream vào repository này.
- Không thay đổi firmware, cấu hình board, partition, Web Admin hoặc workflow của ChatAI TPIOS.
- Không chạy build, GitHub Actions, flash, OTA hoặc kiểm thử phần cứng.

## Quy tắc cập nhật

Mỗi lần rà soát upstream:
1. Ghi ngày và commit SHA mới.
2. Ghi danh sách file thay đổi liên quan.
3. Cập nhật từng tài liệu có bằng chứng source mới.
4. Đánh dấu finding đã sửa, không còn đúng hoặc chưa xác minh.
5. Giữ lịch sử commit trước đó để so sánh.