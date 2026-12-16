# OLED UI Baseline

## Hardware/source configuration

- 128×64 SSD1306 profile, I²C address 0x3C.
- SDA GPIO41, SCL GPIO42.
- Display axes mirrored in board config.
- OLED driver is initialized by the ChatAI board overlay.

## Approved standby clock baseline

**Status:** USER-CONFIRMED — the user reports the current OLED clock presentation is now OK.  
**Source baseline commit:** [`4b47b7c8dbac48ebda063a2c82422f578b26e311`](https://github.com/Truongpink/esp32-claude/commit/4b47b7c8dbac48ebda063a2c82422f578b26e311)  
**Source file:** `scripts/apply_upstream_patches.py` → `patch_oled_digital_clock()`  
**Current main HEAD observed during this documentation update:** `7878479c011134f4eb0bf0d47cf67687235f0b6c` (this later commit only reserves firmware version metadata; it does not change the OLED source patch).

### Clock geometry — preserve exactly

| Property | Baseline value |
|---|---:|
| Clock row vertical translation | 4 |
| Each digit label width | 15 |
| Each digit label height | 32 |
| Digit X transform scale | 384 |
| Digit Y transform scale / full-height value | 320 |

The scale values are LVGL transform-scale units used by the source; do not reinterpret them as percentages or pixels.

### Digit flip animation — required behavior

- Keep the per-digit `DigitFlipState` state and `AnimateDigitFlip()` callback.
- Each changed numeric digit animates independently; the colon positions do not animate.
- The digit collapses vertically from scale Y 320 to 0 during the first half.
- The new character is applied at the midpoint.
- The digit expands vertically from 0 back to scale Y 320 during the second half.
- Animation duration: 260 ms; linear path; animation values 0–512.
- Preserve cancellation/reset behavior when leaving idle, when time is invalid, and when the clock is initialized again. Reset each digit to scale Y 320 before normal display resumes.
- Do not replace this with an instant text update, remove the animation, change its duration/easing, or make all digits animate as one object without explicit user approval.

### Date and surrounding UI

- Preserve the existing date label configuration and DD/MM/YYYY rendering.
- Current source creates the date label at screen width, height 16, with X/Y transform scales 256/256.
- Do not independently redesign, reposition, resize, restyle, or remove the date label as part of a clock-only change unless separately approved.
- Preserve the existing Wi-Fi/status/network indicators and non-idle display behavior.


### Clock font trial — Roboto Condensed Bold

- **SOURCE IMPLEMENTED:** firmware/board/chatai-tpios/roboto_condensed_bold_20.c provides a dedicated LVGL 9.5 font at 20 px / 4 bpp.
- The font subset contains exactly 11 glyphs: digits 0–9 and colon only. Bitmap data is 742 bytes; unused punctuation glyphs and their mapping are excluded.
- Only the eight existing clock digit/colon labels receive this font through lv_obj_set_style_text_font(). BUILTIN_TEXT_FONT, date font, other OLED labels and system fonts are unchanged.
- The board overlay's existing CMake source glob includes board-local *.c files, so no CMake or dependency changes are required.
- Font copyright and SIL Open Font License 1.1 are retained in OFL-RobotoCondensed.txt.
- **PRESERVED:** clock geometry, position, date, per-digit flip animation, 260 ms duration, midpoint switch and all surrounding OLED/firmware behavior.
- **NOT TESTED:** fresh ESP-IDF build, installed firmware and physical OLED rendering. This is a source-level font trial pending user visual evaluation.

## Change-control rules for future OLED work

1. Treat the geometry and digit-flip behavior above as the approved golden reference for the 128×64 OLED standby clock.
2. Any proposed change to digit width/height, row translation, transform scale, animation callback, duration, midpoint behavior, date configuration, or standby layout must be described before editing and approved explicitly.
3. A request to adjust one clock property does not authorize changes to other properties or removal of existing behavior.
4. Keep changes minimal and isolated to the OLED clock. Do not modify Wi-Fi, audio/microphone, Xiaozhi, MQTT/TLS, GPIO, OTA, Web Admin, or other working firmware paths for a clock task.
5. Work on `main` only. No new branches. Do not run GitHub Actions, build, flash, or OTA without separate explicit permission.

## Verification boundary

- **SOURCE-VERIFIED:** the referenced source commit restores the digit-flip animation and retains the geometry values listed above.
- **USER-CONFIRMED:** the user has reported that the current clock presentation is OK.
- **NOT INDEPENDENTLY VERIFIED HERE:** exact installed binary/source-to-device correspondence, a fresh build, and hardware behavior beyond the user's confirmation. Do not infer these from a source commit or a version-reservation commit.
- The latest repository metadata commit observed during this update is a firmware-version reservation only; it is not evidence that a new build or installation occurred.

## Earlier desired UI and remaining context

- Wi-Fi icon at left only when connected.
- Centered HH:MM:SS clock.
- Battery icon/percentage at right only if a valid battery signal exists.
- Bottom scrolling text for device status/conversation.
- Display the router-assigned IP instead of generic “wifi ok”.
- Show meaningful listening, waiting and speaking states.

## Known uncertainty

The user previously reported clock offset/jump after Wi-Fi time synchronization (examples: 22:00 becoming 05:00, 06:00 becoming 13:00). A complete fix has not been independently confirmed in this baseline update. Battery percentage/low-battery notification remains paused due lack of a confirmed measurement signal and no additional hardware allowed.

Do not mark the entire requested OLED layout as fully implemented/verified unless current source and a device test prove each element.
