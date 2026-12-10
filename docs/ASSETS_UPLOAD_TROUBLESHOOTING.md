# Assets BIN upload — investigation, fix and device result

Date: 2026-12-10
Repository: `Truongpink/esp32-claude`
Branch: `main`
Scope: dedicated Web Admin `POST /api/assets` receive/write path only.

## Executive result

- USER-REPORTED: after installing the firmware containing commit `c315af0129182acb389b88dfcb33663c47a6f2dc`, the user reports: "Chạy ok đánh thức cũng được rồi." This is recorded as a successful device result for the Assets upload flow and the wake feature in the user's wording. The assistant did not independently observe the device.
- IMPLEMENTED: commit `c315af0129182acb389b88dfcb33663c47a6f2dc` changes only `firmware/board/chatai-tpios/web_admin_server.cc`. Assets request data is staged in PSRAM first; Flash erase/program starts only after the complete HTTP body has been received. A separate internal-RAM staging buffer is used as the source for `esp_partition_write()`.
- NOT TESTED by the assistant: ESP-IDF compile, GitHub Actions, firmware installation, and physical upload. The user performed the workflow/install/test and reported success.
- OTA handler, OTA partitions, physical partition table, Assets A/B format, checksum/model validation and active-slot switch were not intentionally changed by the final fix.

## User-visible failure history

The Assets BIN was a separate image of approximately 4.1 MB, uploaded from iPhone Safari through the local Web Admin. Firmware OTA upload was repeatedly successful while Assets upload stalled or failed. The repeated attempts consumed substantial time; the user explicitly requested that this be the final repair attempt and that work stop if it failed again.

Observed progress reports over the investigation:
- Early attempts stalled around 6%.
- A later retry on an older installed build reached roughly 78–96% and then stopped.
- A subsequent installed build showed a browser-side disconnect around 23%.
- The browser percentage is not the ESP32's receive or Flash-write percentage. `xhr.upload.onprogress` measures request-body transmission by the browser; the server response only arrives after handler work completes.

## Existing Assets safety design (preserved)

- The physical Assets partition remains 8 MiB.
- Logical slot A is offset 0; logical slot B is offset 4 MiB; each slot is 4 MiB.
- The active slot is stored in NVS namespace `assets_ab`, key `active`.
- Upload targets only the inactive slot.
- The uploaded image is validated for its packed format, checksum, index, wake phrase list and ESP-SR model metadata before changing the active-slot NVS selector.
- A failed/interrupted upload must not activate the partially written target slot.
- No physical partition table change, LongTermMemory partition change, or OTA application partition change is part of this fix.

## Investigation timeline and evidence

### 1. Initial whole-slot erase before receiving the request body

Earlier source inspection found that `AssetsUploadHandler()` erased the full 4 MiB inactive slot before its first `httpd_req_recv()`. The handler therefore did not drain the HTTP request while a long Flash erase was running. This was a credible explanation for the early upload stall: the browser could be blocked by TCP backpressure while the server was not consuming request bytes.

A first correction changed the order to receive a 4 KiB block, erase its corresponding sector, and write that block. It avoided the full-slot pre-erase and kept RAM bounded, but the user later reported further stalls. This showed that solving the initial pre-erase problem was not sufficient.

### 2. Receive timeout handling and duplicate preflight work

Source review also found:
- The handler originally treated every non-positive receive result as a hard failure, without retrying `HTTPD_SOCK_ERR_TIMEOUT`.
- The selected/fallback slot validation path could perform duplicate checksum/index scans before receiving the request body.
- The Web Admin browser progress represented browser transmission only, not server-side Flash write or validation.

The timeout/preflight correction added bounded retries for HTTPD receive timeouts, avoided redundant validation when the selected slot was already valid, and retained the legacy-image overlap guard. These were real source-level improvements, but they did not prove the final intermittent socket failure was solved.

### 3. Runtime diagnostic evidence

The user supplied this diagnostic snapshot from a failed upload:

| Field | Observed value |
|---|---:|
| Request size | 4,058,859 bytes |
| ESP32 bytes received | 1,346,400 bytes |
| ESP32 bytes written | 1,343,488 bytes |
| Last receive result | -1 |
| errno | 5 (EIO) |
| socket SO_ERROR | 0 |
| socket FD | 57 |
| receive timeout count | 0 |
| elapsed time | 31,715 ms |
| age since last successful receive | 14,734 ms |
| max erase time | 39 ms |
| max write time | 26 ms |
| total erase time | 8,169 ms |
| total write time | 7,446 ms |
| free heap | 7,340,047 bytes |
| largest free block | 7,077,888 bytes |
| Wi-Fi connected | true |
| RSSI | -38 dBm |

Interpretation:
- The device had received about 33.2% of the request; written bytes were close to received bytes.
- No HTTPD receive timeout was counted. The terminal error was EIO, not the configured HTTPD timeout.
- Heap and reported Wi-Fi signal were healthy at the snapshot.
- The last successful receive was almost 15 seconds before the failing call.
- `SO_ERROR=0` did not identify the internal LWIP error.
- The evidence did not prove a Wi-Fi disconnect, heap exhaustion, or one specific socket-lifecycle defect.

### 4. LWIP / ESP-IDF source tracing

The ESP-IDF v6.1 LWIP mapping showed that errno EIO can be produced by the LWIP `ERR_ARG` mapping or an invalid/out-of-range error value. Normal close/reset/timeout paths map to other errno values. The `ERR_ARG` path in `netconn_recv_tcp_pbuf_flags()` checks for a null connection or a non-TCP netconn.

This was a useful diagnostic lead, not proof of the device's exact internal `err_t`: the application-level `errno` and `SO_ERROR` snapshot did not expose the original LWIP error value. No claim is made that the exact root cause of EIO was conclusively identified.

The source comparison also established that OTA and Assets use the same HTTP server and raw browser upload pattern, but their write paths differ:
- OTA receives in 1 KiB pieces and calls `esp_ota_write()` as it receives.
- Assets received larger blocks and interleaved request reception with explicit sector erase and partition writes.
- This difference made the Assets receive/Flash coupling the most actionable architectural risk to remove.

### 5. Final repair: stage the full request before Flash work

Commit: `c315af0129182acb389b88dfcb33663c47a6f2dc`
Message: `Fix Assets upload by staging request in PSRAM`
Parent: `be87d0388ca0a67dbbce4f44c757d17b7db9fa6c`
File changed: `firmware/board/chatai-tpios/web_admin_server.cc` only.

The handler now performs these phases:

1. Allocate a request-sized staging buffer from PSRAM using `heap_caps_malloc(image_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)`.
2. Allocate a separate 4 KiB internal-RAM buffer for Flash programming using `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`.
3. If either allocation fails, return an explicit service error before erasing or writing Flash. The active Assets slot remains untouched.
4. Receive the complete HTTP request body into PSRAM. During this phase the handler does not erase or program the Assets partition.
5. Retry bounded HTTPD receive timeouts; record receive failures and return an error for unrecoverable socket failure.
6. Only after the complete body has arrived, erase the corresponding sectors in the inactive slot.
7. Copy each 4 KiB (or final partial block) from PSRAM into the internal-RAM staging buffer, then call `esp_partition_write()`.
8. Continue through the existing full target validation and active-slot selection flow.
9. RAII wrappers free both staging buffers on every return path.

Why the internal-RAM buffer matters:
- The complete upload is staged in PSRAM to avoid tying HTTP reception to Flash operations.
- The PSRAM pointer is not passed directly to `esp_partition_write()`; data is copied to an explicitly allocated internal-RAM buffer first. This keeps the Flash API's source buffer out of external PSRAM.

### 6. What the final change did not do

- Did not modify `OtaUploadHandler()` or the OTA upload UI.
- Did not change `POST /api/assets`, browser XHR behavior, or the Assets file format.
- Did not change A/B slot offsets/sizes, NVS selector, checksum, index, wake phrase or model validation.
- Did not alter the physical partition table or LongTermMemory region.
- Did not add a new dependency or background task.
- Did not run GitHub Actions, build, flash or OTA from the assistant side.

## Device result and evidence classification

- USER-REPORTED: user installed the updated firmware and reported that it now runs/works, adding that wake/activation also works ("Chạy ok đánh thức cũng được rồi").
- Treat this as a successful real-device report for the user's tested scenario.
- It is not an independently reproduced assistant test and does not prove all file sizes, all iPhone/network conditions, power-loss interruption recovery, or long-duration reliability.
- The exact internal LWIP cause behind the previous EIO remains NOT VERIFIED. The final fix removes the receive/Flash interleaving from the Assets handler and the user reports that the resulting upload works; do not retroactively claim that EIO's precise internal origin was proven.

## Lessons for future firmware/Web Admin work

1. **Change the architecture when the evidence points to coupled phases.** Repeatedly adjusting timeouts, chunk sizes or retry counts is not a substitute for separating network I/O from long Flash operations.
2. **Keep request reception and Flash programming separate when memory permits.** For this board, the request is roughly 4.1 MB and the hardware has PSRAM; full staging was a practical option.
3. **Respect memory capabilities.** Allocate the large staging area from PSRAM, but use a small internal-RAM staging buffer for Flash programming. Do not assume any pointer is suitable for every ESP-IDF API.
4. **Protect A/B invariants.** Write only to the inactive slot and do not change the active selector until the full image has passed validation.
5. **Do not infer server progress from browser progress.** Distinguish browser bytes sent, ESP32 bytes received, bytes written, and post-write validation.
6. **Keep error labels honest.** EIO plus `SO_ERROR=0` is not enough to claim a particular Wi-Fi, TCP, LWIP or HTTPD root cause.
7. **Compare working and failing paths.** OTA worked while Assets failed; compare their request handling and storage operations, then change only the failing path.
8. **Set a stop condition.** If the final user-installed repair had failed, the agreed course was to stop work on this Assets issue rather than continue speculative repeated edits.

## Future regression checklist

- [ ] Upload a valid Assets BIN from iPhone Safari through the same-origin Web Admin.
- [ ] Confirm browser request transmission completes and the server returns success.
- [ ] Confirm server reports expected received/written byte counts.
- [ ] Confirm full checksum/index/model/wake-phrase validation succeeds.
- [ ] Confirm active-slot selector changes only after successful validation.
- [ ] Confirm the newly active slot loads and wake detection remains operational.
- [ ] Test an interrupted upload and confirm the previously active slot remains selected.
- [ ] Test a BIN too large for the target slot and confirm it is rejected before Flash modification.
- [ ] Reconfirm firmware OTA remains unchanged and functional.

Do not rerun a full regression suite or modify this flow without a concrete failure report and an approved scope. The user's current report is successful; treat this as a stable checkpoint.
