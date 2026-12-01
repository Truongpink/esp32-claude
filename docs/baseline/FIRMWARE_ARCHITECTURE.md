# Firmware Architecture

## Build-time composition

The repository is an overlay, not a full vendored XiaoZhi checkout. `scripts/prepare_upstream.py` fetches the exact XiaoZhi commit `4de00aed740595a8713b01f8332b9b2cf30685bc`, verifies the checkout, and invokes `scripts/apply_upstream_patches.py`. The workflow builds the prepared tree with ESP-IDF 6.1 for `esp32s3`.

Key repository-owned components:
- `firmware/board/chatai-tpios/`: board profile, pin config, Web Admin page and server.
- `firmware/protocols/gemini_live_protocol.cc/.h`: Gemini Live protocol implementation.
- `scripts/`: deterministic upstream patchers and Wi-Fi portal integration.
- `.github/workflows/build-firmware.yml`: manual release/build workflow.

## Runtime layers

1. Board layer: GPIO, I²C OLED, amplifier, buttons and codec configuration.
2. XiaoZhi application/audio services: microphone capture, AFE, speaker output, button/application state and original protocol interface.
3. Protocol layer: GeminiLiveProtocol selected from NVS when enabled with an API key; otherwise the upstream XiaoZhi protocol path remains selected.
4. Web Admin: separate station-mode HTTP server for status, Gemini configuration, model discovery and OTA.
5. Wi-Fi provisioning: upstream AP/captive setup path, patched to use the ChatAI admin asset while retaining provisioning routes.

## Audio ownership

XiaoZhi's normal audio pipeline is Opus encode/decode. Gemini requires PCM16:
- AFE produces 16 kHz mono PCM.
- Gemini uplink serializes short PCM frames as base64 JSON.
- Gemini response inlineData is base64-decoded as 24 kHz mono PCM16.
- The PCM bridge bypasses the Opus encode/decode path only while Gemini PCM mode is enabled.
- Speaker output remains scheduled through AudioOutputTask.
- Current patch adds a lazily allocated 2 MiB PSRAM ring for Gemini playback; normal XiaoZhi sessions should not reserve it.

The ring-buffer implementation is source-present and firmware 15 build-verified. Its acoustic continuity, overflow behavior under real-time load and long-duration stability still require device evidence.

## Shared-resource risks

Wi-Fi, HTTP status/model polling, OTA flash writes, audio tasks, PSRAM, BLE scanning and OLED updates share finite CPU/memory/network resources. OTA has priority. Avoid concurrent scans/model fetches/audio diagnostics during OTA. Keep network callbacks short and bounded.

## State and configuration

Gemini settings are stored in NVS namespace `gemini`. Device Web Admin exposes only non-secret status/config fields; API keys must never be returned to browser or logged. Firmware version is compiled from workflow variable `CHATAI_FIRMWARE_VERSION`.
