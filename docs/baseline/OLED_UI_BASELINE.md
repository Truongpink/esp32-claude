# OLED UI Baseline

## Hardware/source configuration

- 128×64 SSD1306 profile, I²C address 0x3C.
- SDA GPIO41, SCL GPIO42.
- Display axes mirrored in board config.
- OLED driver is initialized by the ChatAI board overlay.

## Desired UI recorded from user

- Wi-Fi icon at left only when connected.
- Centered HH:MM:SS clock.
- Battery icon/percentage at right only if a valid battery signal exists.
- Bottom two-line solar/lunar calendar while idle; restore device status/conversation text when the device is active.
- Display the router-assigned IP instead of generic “wifi ok”.
- Show meaningful listening, waiting and speaking states.

## Known uncertainty

The user reported clock offset/jump after Wi-Fi time synchronization (examples: 22:00 becoming 05:00, 06:00 becoming 13:00). A complete fix has not been confirmed. Battery percentage/low-battery notification is paused due lack of a confirmed measurement signal and no additional hardware allowed.

Do not mark the requested final layout as fully implemented/verified unless current source and a device test prove each element.

## Flip-clock reference implementation — source updated 2026-12-13

- Reference: `IMG_0423.jpeg` in the repository. Layout uses six large digit cells grouped as HH / MM / SS, with a visible gap between groups.
- Six digit labels use compact 13×18px layout boxes with the existing Noto Sans 14px font. The glyph/tile presentation scales horizontally to 1.25× and vertically to 1.75× (448/256), keeping the six cells and HH / MM / SS group gaps within the 128px display width. Flip animation collapses/expands against the same 448 scale (0→896).
- This deliberately reuses the existing 1bpp Noto Sans font instead of linking the 30px 4bpp font asset, avoiding an approximately 1.46 MB font object that could consume OTA application-partition headroom.
- The 128×64 idle layout reserves 16px for the top status row, 32px for the six-digit clock row, and 8px each for two compact calendar lines (64px total). The existing content panel is explicitly reduced to zero height and zero flex growth while idle, then restored to content sizing and flex growth when the device becomes active. This prevents the hidden conversation panel from consuming the vertical space and pushing the clock/calendar below the screen. Calendar text uses 0.5× scaling.
- The SSD1306 is monochrome: the flip tiles use a solid white fill with black digits for maximum contrast. A true green tile cannot be produced on this hardware.
- First calendar line: Gregorian date plus Vietnamese lunar day/month. A trailing `*` marks a leap lunar month.
- Second calendar line: Vietnamese weekday plus the lunar-year Can Chi name.
- Lunar conversion uses the Vietnam UTC+7 timezone and the standard new-moon / solar-longitude method, including leap-month detection.
- Existing one-second OLED update path, Wi-Fi/battery status icons, audio, buttons and OTA partition/update flow remain unchanged. SNTP initialization now uses the ESP-IDF default auto-start configuration rather than setting `start=false` and making a second explicit start call.
- Firmware version metadata is now sourced from `CHATAI_FIRMWARE_VERSION` via the root ESP-IDF `PROJECT_VER`, so `esp_app_desc->version` matches the OTA filename/release version. The previous component-only compile definition did not update the application descriptor used by `SystemInfo::GetUserAgent()`.

### Verification status

- VERIFIED: the patch script is called by `prepare_upstream.py` before the build; the OLED setup and update anchors are unique; idle layout geometry is 16+32+8+8=64px; the hidden conversation panel is explicitly removed from flex layout while idle and restored for active states; font scaling and monochrome tile styling are explicit; no additional display task, timer, Wi-Fi client or NTP client is introduced.
- VERIFIED (algorithm spot checks in a local calculation): 2024-02-10 → lunar 01/01/2024; 2025-07-25 → lunar 01/06/2025 leap month; 2025-08-23 → lunar 01/07/2025.
- NOT TESTED: ESP-IDF compile, firmware image size, physical OLED appearance, Vietnamese glyph rendering after scaling, and actual on-device leap-month display. Physical confirmation still requires the user-run GitHub Actions build and OTA installation. GitHub Actions/build/flash were not run.
