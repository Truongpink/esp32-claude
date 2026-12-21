# Feature inventory — SmartPhoneMini Public

## Bản Public / Lite

Danh sách dưới đây tổng hợp README và cây source tại commit ghim; mức độ hoàn thiện runtime chưa được kiểm thử độc lập.

- Home screen, lock screen, control center, status bar và theme.
- Clock, alarm, calendar, notes, sketch, calculator.
- Weather, files, cleaner, flashlight, converter, currency và system/settings.
- Music, photos, media playback và built-in games.
- Voice assistant Xiaozhi.
- YouTube client đi kèm Windows PC companion server.
- J2ME game runner; thư viện runtime chính được cung cấp dạng binary `.a`.

Tên app hoặc module có thể thay đổi theo commit; hãy đối chiếu source tree mới nhất trước khi kết luận app còn tồn tại.

## Bản Full được README nhắc đến

README đánh dấu các mục sau thuộc Full/đóng mã nguồn, không có implementation tương ứng để kiểm tra trong Public snapshot:
- Gemini.
- Maps.
- TikTok app/client.
- 3D game.
- Video player từ SD.
- File transfer.
- Backup.
- PC keyboard.

Một số server-side helper hoặc script trong Public không đồng nghĩa app Full tương ứng đã được công khai.

## Phụ thuộc ngoài thiết bị

| Tính năng | Phụ thuộc |
|---|---|
| YouTube | Windows PC chạy `YouTubeServer/START.bat`, Python, yt-dlp, FFmpeg và cùng mạng Wi-Fi |
| TikTok helper | Có script `YouTubeServer/TIKTOK.bat` và `tiktok.py`; README nói app TikTok thuộc Full. Không suy diễn app đã có trong Public |
| J2ME | File JAR trên microSD; thư viện runtime binary được đóng gói |

## Giới hạn cần nhớ

- README tự mô tả dự án là thử nghiệm/hobby, chưa phải sản phẩm thương mại.
- Một số tính năng có thể giật/lag hoặc chưa hoàn thiện.
- Không có kết quả benchmark, endurance test hay kiểm thử phần cứng độc lập trong hồ sơ này.
- Không đồng nhất “có file source” với “tính năng hoạt động hoàn chỉnh”.