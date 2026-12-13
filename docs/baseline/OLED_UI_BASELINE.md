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
- Bottom scrolling text for device status/conversation.
- Display the router-assigned IP instead of generic “wifi ok”.
- Show meaningful listening, waiting and speaking states.

## Known uncertainty

The user reported clock offset/jump after Wi-Fi time synchronization (examples: 22:00 becoming 05:00, 06:00 becoming 13:00). A complete fix has not been confirmed. Battery percentage/low-battery notification is paused due lack of a confirmed measurement signal and no additional hardware allowed.

Do not mark the requested final layout as fully implemented/verified unless current source and a device test prove each element.
