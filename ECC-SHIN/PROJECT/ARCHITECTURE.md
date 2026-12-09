# ChatAI TPIOS — Architecture Memory

## Repository-documented architecture
- Target: ESP32-S3; standalone ESP-IDF project at `firmware/standalone`.
- README describes firmware-owned Wi-Fi, audio I/O, OLED, local Web Admin, NVS settings and direct Gemini Live WSS/TLS connection.
- README describes mono PCM16 microphone input at 16 kHz and speaker output at 24 kHz.
- Web Admin is local and handles Gemini API key entry/replacement/deletion.
- Display documented as SSD1306 128×64 at I²C address 0x3C.

## Security and deployment boundaries
- README states local Web Admin uses HTTP and NVS encryption is not enabled; restrict access to trusted local networks.
- README documents application-only OTA against a 16 MB dual-slot layout. The physical board's installed partition table has not been independently read back.
- Do not expose Web Admin publicly or log API keys.

## Verification limits
The above is repository documentation evidence, not proof of runtime behavior. Confirm current source before modifying architecture.\n\n## Gemini Live + LongTermMemory — user-reported runtime checkpoint (2026-12-09)\n- Current build source selects `GeminiLiveProtocol` through the build overlay. Gemini Live exposes `remember_memory` and `search_memory` function declarations, handles incoming `toolCall` messages, and returns matching `toolResponse.functionResponses`.\n- The setup correction is recorded in commit `d3831919752f52e22e82dbf57f60aa261c3e2473`: remove the unsupported `toolConfig.functionCallingConfig` object while preserving the memory function-calling path.\n- **USER-REPORTED:** after installing the corrected firmware, Gemini Live connects and runs, and saved long-term memories can be recalled correctly in follow-up questions. The user describes overall operation as fairly stable.\n- This is user-reported hardware behavior, not independently reproduced by the assistant. It confirms the basic connection/save/recall path exercised by the user, not exhaustive or long-duration testing.\n- Host tests remain NOT TESTED in this environment. Microphone/speaker measurements, stress testing, exhaustive reboot persistence, and physical partition-table readback remain NOT TESTED unless separately evidenced.\n- Treat Gemini Live setup and LongTermMemory integration as a working baseline; preserve the current tool declarations, `BLOCKING` behavior, tool-call/response flow, and persistent store during unrelated work.
