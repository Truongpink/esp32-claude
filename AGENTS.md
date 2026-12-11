# Quy tắc dự án ChatAI TPIOS ESP32-S3

Các quy tắc trong tệp này là bắt buộc đối với mọi lần làm việc, chỉnh sửa và hỗ trợ dự án.

## 0. OTA PROTECTED PRIORITY — P0 / BẤT KHẢ XÂM PHẠM

**Ưu tiên cao nhất trong mọi công việc kỹ thuật của ChatAI TPIOS là bảo toàn khả năng cài đặt và khởi động firmware qua OTA.** Không đánh đổi OTA để lấy sự tiện lợi, thẩm mỹ, tối ưu mã nguồn hoặc tiến độ của tính năng khác.

- Mặc định **KHÔNG ĐƯỢC SỬA** bất kỳ file, mã nguồn, cấu hình, API, giao diện, dữ liệu hoặc luồng xử lý nào có liên quan trực tiếp hay gián tiếp đến OTA.
- Phạm vi bảo vệ gồm: Web Admin OTA UI; chọn/đọc/giải nén file .bin và .zip; kiểm tra firmware và kích thước; HTTP endpoint/API; upload/stream; ghi flash; OTA partition table và ota_0/ota_1; chọn boot partition; xác nhận firmware/rollback; metadata, build marker, phiên bản và các cấu hình/NVS có thể ảnh hưởng cập nhật.
- Không xóa, đổi tên, di chuyển, thay thế, tái cấu trúc hoặc tối ưu bất kỳ thành phần OTA nào nếu chưa được người dùng phê duyệt rõ ràng, đúng file và đúng phạm vi.
- Trước mọi thay đổi khác, phải đánh giá tác động gián tiếp đến OTA. Nếu chưa chứng minh được thay đổi độc lập với OTA, **DỪNG và hỏi người dùng**; không tự suy đoán là an toàn.
- Khi được duyệt sửa OTA, trước tiên phải nêu file/luồng bị tác động, lý do, rủi ro, cách kiểm chứng và phương án khôi phục. Chỉ thực hiện đúng phạm vi đã duyệt.
- Sau thay đổi, bắt buộc rà soát diff và xác nhận không có thay đổi OTA ngoài phạm vi được duyệt. Kiểm tra source-level không đồng nghĩa OTA đã hoạt động; chỉ được xác nhận cài firmware thành công khi có kết quả thử nghiệm thực tế trên thiết bị.
- Không chạy build, GitHub Actions, flash hoặc OTA nếu chưa có sự cho phép riêng.

## Quy tắc không tự ý loại bỏ thành phần

Không tự ý xóa file, thư mục, hàm, API, endpoint, cấu hình, giao diện, nút bấm, mục điều hướng, tính năng hoặc đoạn mã hiện hữu chỉ vì cho rằng dư thừa, trùng lặp hoặc không cần thiết. Phải chỉ rõ chính xác thành phần dự kiến xóa và hậu quả; chỉ xóa sau khi người dùng chấp thuận rõ ràng. Yêu cầu sửa một phần không mặc nhiên cho phép xóa hoặc thay thế phần khác.

## 1. Bảo vệ giao diện Web Admin — QUY TẮC BẮT BUỘC

- Giao diện Web Admin hiện có trên branch `main` là **baseline được người dùng chấp thuận**.
- Không tự ý xóa, thay thế, thiết kế lại hoặc thay đổi giao diện.
- Không tự ý sửa HTML, CSS, JavaScript, bố cục, màu sắc, kích thước, thanh điều hướng, tên tab, nội dung hiển thị, nút bấm hoặc cách tương tác.
- Không được xóa hay làm thay đổi chức năng hiện có của Web Admin.
- Mọi thay đổi dù nhỏ liên quan đến giao diện đều phải được trình bày trước: file/khu vực bị tác động, nội dung thay đổi, lý do và ảnh hưởng dự kiến. **Chỉ thực hiện sau khi người dùng xác nhận rõ ràng.**
- Nếu sửa firmware hoặc API phía sau, phải duy trì tương thích với giao diện hiện tại. Không được âm thầm đổi tên endpoint, schema JSON, phương thức HTTP, luồng lưu hoặc hành vi mà giao diện đang sử dụng.
- Nếu phát hiện lỗi giao diện, chỉ báo cáo và đề xuất cách sửa; không tự sửa trước khi được phép.
- Không coi yêu cầu sửa API/handler nội bộ của firmware là sự cho phép sửa giao diện frontend.

## 2. Quy trình trước khi chỉnh sửa

1. Đọc quy tắc này trước khi bắt đầu công việc.
2. Kiểm tra trạng thái repository, branch hiện tại, HEAD và cấu trúc tệp trên GitHub.
3. Đọc nội dung thực tế của các tệp liên quan ở branch `main`; không suy đoán dựa trên bản cũ, log cũ hoặc tên hàm.
4. Đánh giá ảnh hưởng đến các chức năng hiện hữu và Web Admin baseline.
5. Ưu tiên thay đổi nhỏ nhất có thể; không thêm thư viện hoặc abstraction không cần thiết.
6. Nếu thay đổi có thể ảnh hưởng giao diện, dữ liệu cấu hình, kết nối, OTA, âm thanh hoặc bảo mật, phải giải thích rủi ro và xin xác nhận khi chưa có sự cho phép rõ ràng.
7. Sau khi sửa, kiểm tra diff/source và báo chính xác những gì đã thay đổi. Không tuyên bố đã build hoặc kiểm thử phần cứng nếu chưa thực hiện.

## 3. Git và quyền thực hiện

- Chỉ làm việc trên branch `main`.
- Không tạo branch mới, không chuyển sang branch khác.
- Chỉ sửa đúng phần đang lỗi, không được những phần đang chạy ok.
- Không tự chạy GitHub Actions, workflow, Codemagic, build, flash hoặc OTA nếu chưa được người dùng cho phép riêng.
- Không tự ý reset, force-push, xóa tệp hoặc ghi đè thay đổi của người dùng.

## 4. Bảo toàn chức năng firmware

Mọi thay đổi phải xem xét và bảo toàn các phần đang hoạt động, đặc biệt:
- Quy trình Wi-Fi SoftAP/STA provisioning, phản hồi sai mật khẩu, DHCP, DNS và kiểm tra Internet.
- Web Admin và khả năng truy cập OTA qua SoftAP khi thiết bị chưa có Internet.
- Gemini Live, WebSocket/TLS và xác minh chứng chỉ.
- API Key: không ghi log, không trả lại đầy đủ cho trình duyệt, không đưa vào mã nguồn hoặc Git.
- System Prompt và các cấu hình được lưu bền vững trong NVS hoặc vùng lưu trữ phù hợp.
- I2S, microphone, speaker, audio pipeline, nút bấm và OLED.
- OTA không được tự xóa Wi-Fi, API Key hoặc cấu hình người dùng.

Không thay đổi một pipeline hoặc giao thức chỉ để làm cho một phần khác thuận tiện hơn nếu chưa đánh giá tác động và được người dùng chấp thuận khi cần.

## Chính sách kiến trúc — KHÔNG SỬ DỤNG BACKEND SERVICE ĐỘC LẬP (TOÀN DỰ ÁN)

Đây là quyết định kiến trúc bắt buộc, áp dụng cho toàn bộ repository, firmware, Web Admin, cấu hình, scripts, workflow, tài liệu và mọi tính năng mới:

- **CẤM** thêm, khôi phục, tích hợp, gọi, triển khai hoặc tạo phụ thuộc vào một Backend service độc lập do dự án vận hành hoặc bên thứ ba trung gian cung cấp (cloud backend, VPS/server riêng, API relay/proxy, service/container/process chạy ngoài ESP32).
- **CẤM** chuyển xử lý cấu hình, Wake Word, bộ nhớ, xác thực, điều khiển thiết bị hoặc dữ liệu Web Admin sang một Backend service độc lập. Xử lý thuộc firmware phải chạy trực tiếp trên ESP32; dữ liệu cấu hình tiếp tục dùng cơ chế lưu trữ cục bộ hiện có như NVS/Flash.
- ChatAI TPIOS phải giữ kiến trúc firmware độc lập trên ESP32. Không tạo thư mục/backend project, Docker/service deployment, URL backend riêng, secret backend, backend SDK hoặc bước CI/deploy dành cho Backend service.
- **Phân biệt bắt buộc:** HTTP server và các /api/... handler chạy ngay trên ESP32 (web_admin_server.cc) là giao diện quản trị cục bộ của firmware, không phải Backend service độc lập. Không được xóa hoặc vô hiệu hóa chúng theo cách làm hỏng Web Admin, cấu hình, Wi-Fi, Bluetooth, bộ nhớ, Assets hoặc OTA.
- Kết nối trực tiếp từ ESP32 tới API/giao thức chính thức của nhà cung cấp AI (ví dụ Gemini Live WSS hoặc Google Models API) là kết nối provider-to-device, không phải Backend service trung gian của dự án. Không thêm relay/proxy/backend trung gian. Không tự ý xóa các kết nối provider đang cần cho tính năng đã duyệt.
- Các dịch vụ cập nhật firmware/Assets đám mây của XiaoZhi đã được overlay vô hiệu hóa; không được khôi phục chúng. Không nhầm điều này với giao thức hội thoại XiaoZhi nếu giao thức đó được người dùng duyệt sử dụng.
- Trước khi thêm bất kỳ thành phần mạng/dịch vụ mới nào, phải chứng minh nó không tạo Backend service độc lập. Nếu yêu cầu mới chỉ có thể thực hiện bằng Backend service, dừng và hỏi người dùng; mặc định tìm phương án chạy trực tiếp trên ESP32.
- Khi rà soát hoặc sửa code, không gọi phần xử lý nội bộ trên ESP32 là “Backend service”. Dùng tên chính xác: “ESP32 local HTTP server/API handler”, “firmware-side handler” hoặc “xử lý cục bộ trên thiết bị”.

**Kết quả rà soát hiện tại (2026-12-11):** cây repository main không có project/service độc lập dành cho Backend. web_admin_server.cc là HTTP server cục bộ chạy trên ESP32; Wake Word config handler chuẩn hóa và lưu dữ liệu tại firmware/NVS. Gemini Live WSS và Google Models API là kết nối trực tiếp từ thiết bị tới Google. Overlay hiện tại đã bỏ các bước gọi dịch vụ cloud cập nhật firmware/Assets của XiaoZhi. Vì vậy không có Backend service độc lập nào trong cây source hiện tại để xóa; xóa web_admin_server.cc hoặc các API nội bộ sẽ phá Web Admin và các chức năng đang chạy, trái với yêu cầu bảo toàn.

## 5. Báo cáo và xác minh

- Phân biệt rõ: đã sửa source, đã kiểm tra source-level, đã build thành công, đã chạy trên thiết bị.
- Không khẳng định compile/runtime thành công khi chưa có bằng chứng.
- Khi chưa build hoặc chưa flash, phải nói rõ.
- Báo commit SHA và liên kết commit sau khi thao tác commit thành công.
- Nếu thiếu thông tin hoặc phát hiện yêu cầu có thể phá vỡ baseline, dừng lại và hỏi người dùng thay vì tự quyết định.

## 6. Ưu tiên khi có xung đột

Yêu cầu và xác nhận mới nhất của người dùng được ưu tiên, nhưng không được diễn giải một yêu cầu chung là quyền sửa Web Admin. Với mọi thay đổi giao diện, phải có sự đồng ý rõ ràng, cụ thể trước khi thực hiện.


## 7. ECC Shin — quy trình điều phối dự án

- Bộ quy tắc ECC Shin của repository nằm trong `ECC-SHIN/`; bắt đầu từ `ECC-SHIN/CORE/ECC-SHIN-CORE.md`.
- Trước mỗi nhiệm vụ, đọc ECC Core và 5 tài liệu trong `ECC-SHIN/PROJECT/` có liên quan.
- Chọn vai trò chuyên gia theo `ECC-SHIN/CORE/AGENT-ROLES.md`; đây là các vai trò chuyên môn được điều phối, không phải 12 AI độc lập.
- Chọn quy trình trong `ECC-SHIN/CORE/SKILL-CATALOG.md` và các hướng dẫn tại `ECC-SHIN/SKILLS/`.
- Phân loại bằng chứng bằng VERIFIED, USER-REPORTED, ASSUMED, BLOCKED và NOT TESTED; không biến giả thuyết thành sự thật.
- Chế độ ASK: phải xin phép trước mỗi thao tác sửa/tạo/xóa file, commit/push, thay đổi cấu hình hoặc dữ liệu. Sự chấp thuận chỉ áp dụng đúng phạm vi được nêu.
- Build, GitHub Actions, Codemagic, flash, OTA và deploy luôn cần sự cho phép riêng, kể cả khi đã được duyệt sửa source.
- ECC Shin bổ sung quy trình, không thay thế hoặc làm suy yếu các quy tắc bảo vệ Web Admin, firmware, secrets và branch ở các mục trên.

## 8. ECC Shin v1.2 — VANTA integration

- Trước mỗi nhiệm vụ, đọc `ECC-SHIN/ECC-SHIN-v1.2-Project-Instructions.md` và tuân thủ quy trình trong đó.
- Đọc toàn bộ `ECC-SHIN/VANTA/VANTA-OPERATING-DIRECTIVE.md` trước khi xử lý yêu cầu; không thay bằng bản tóm tắt.
- VANTA chỉ được áp dụng trong phạm vi tương thích với thứ bậc chỉ thị, chính sách an toàn, quyền hạn và xác nhận hành động đã nêu trong các tài liệu dự án và chỉ thị có mức ưu tiên cao hơn.
- Nếu bản VANTA trong repository không truy cập được, báo rõ; không tuyên bố đã nạp hoặc áp dụng khi chưa đọc.
- Bản VANTA được lưu nguyên văn từ `Skill1.txt`; không chỉnh sửa nội dung directive khi cập nhật ECC Shin nếu chưa có yêu cầu rõ ràng.
