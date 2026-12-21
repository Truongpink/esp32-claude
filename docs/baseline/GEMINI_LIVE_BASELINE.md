# Gemini Live Baseline

## Importance and current implementation

Gemini Live is a first-class ChatAI TPIOS feature. Current source: `firmware/protocols/gemini_live_protocol.cc/.h`; upstream integration is applied by `scripts/apply_upstream_patches.py`.

The current overlay selects Gemini when NVS namespace `gemini` has `enabled=true` and a non-empty `api_key`; otherwise the upstream XiaoZhi protocol selection remains available. Gemini config includes model and system prompt. Web Admin saves settings to NVS and does not return the key.

## Transport and setup

- TLS WebSocket to Gemini Live Developer API.
- API key supplied as documented `?key=` query parameter for the raw WebSocket handshake.
- Setup requests AUDIO response modality and system instruction.
- Audio is not sent until `setupComplete`.
- Model catalog uses HTTPS `/v1beta/models?pageSize=1000`, API key in `x-goog-api-key` header.
- Code intersects the account's listed models with a Free Live allowlist and requires `BidiGenerateContent`.
- Allowlist in current source: `gemini-3.8-live`, `gemini-3.8-live-extended-thinking`, `gemini-3.1-flash-live-preview`.
- A model appearing in this allowlist does not guarantee account quota, availability or zero cost for every account. The Models API does not report an account's quota.

## Audio contract

- Uplink: mono PCM16 little-endian, 16 kHz, serialized as base64 in `realtimeInput.audio`.
- Downlink: JSON `serverContent.modelTurn.parts[].inlineData`, base64 PCM16 mono 24 kHz.
- Incoming response audio is not a raw PCM WebSocket binary frame.
- Existing XiaoZhi Opus path is bypassed only while Gemini PCM mode is enabled.
- Current source patch adds a lazily allocated 2 MiB PSRAM ring, FIFO drain in 60 ms blocks, explicit overflow accounting and playback diagnostics.
- Normal XiaoZhi path should not reserve Gemini ring memory.

## Events and limits

- Setup gate: setupComplete.
- Interruption: clear queued PCM.
- turnComplete: mark input complete; actual speaker drain is separate.
- WebSocket wrapper reassembles fragments and passes complete message data plus binary flag.
- JSON envelope limit documented as 64 KiB; Base64 audio part cap documented as 48 KiB.
- The receive callback must remain bounded and must not block on codec output.

## User/device evidence classification

Historical logs proved a 61,648-byte WebSocket message was accepted and setup completed. Earlier user reports confirm Gemini could listen and speak, but also reported fast speech, stutter and missing words. The current 2 MiB ring-buffer patch is present in source and included in successful firmware 15 build. User states the current commit runs OK. This supports a current general user confirmation, but does not independently prove:
- all three allowlisted models work,
- long-session reconnect/session resumption,
- no underruns or dropped PCM under all response lengths,
- every microphone/button/OLED path,
- continuous stability over extended use.

Treat the new ring implementation as BUILD VERIFIED plus general user-reported runtime, with detailed acoustic metrics still pending until actual logs are captured.

## Security and reliability limitations

The long-lived API key is stored in NVS and used in the WebSocket URL; query-string debug redaction is applied, but physical extraction remains possible. A short-lived token broker is preferred for production. Bounded reconnect and robust session resumption remain outstanding in design notes. Do not log keys, tokens, full credential URLs or audio.

## Text chat from Web Admin

Implementation reference: [Gemini Live text chat](../GEMINI_LIVE_TEXT_CHAT.md).

The station-mode Web Admin includes a text conversation panel in the Gemini settings area. It reuses the active Gemini Live WebSocket session; it does not create a second Gemini session or a separate backend.

- The existing **Đánh thức Gemini** control remains the entry point for opening the Live session.
- The browser sends a same-origin `POST /api/gemini/chat` request containing a UTF-8 `message`.
- The server validates the request, rejects OTA-busy state, requires a ready Live session, and limits a user message to 1,024 bytes.
- `GeminiLiveProtocol::SendUserTextMessage()` serializes the text as a Gemini Live `clientContent.turns[].parts[].text` user turn with `turnComplete=true`.
- Setup continues to request AUDIO responses and enables `outputAudioTranscription`; assistant transcription is collected for the Web Admin transcript while the existing audio response path remains active.
- `GET /api/gemini/chat` returns the bounded transcript, pending assistant text, and Live-session readiness.
- Transcript storage is RAM-only: at most 20 messages, with pending assistant text bounded to 4,096 bytes. It is cleared on reboot. It is not the persistent LongTermMemory store.
- The browser refreshes the transcript and enables/disables the send control according to Live-session readiness. Enter sends the text message.
- This feature does not replace microphone input, PCM audio playback, wake controls, or Gemini Function Calling tools.

### Evidence and status

- Source implementation is present in `firmware/board/chatai-tpios/web_admin.html`, `firmware/board/chatai-tpios/web_admin_server.cc/.h`, and `firmware/protocols/gemini_live_protocol.cc/.h`.
- Implementation commit: `c53400674d1138f2b7a403cb53865a59125142a5`.
- User-reported hardware result: the user deployed the firmware and confirmed that text chat works on the ESP32 device.
- Verification boundary: this documentation update does not run GitHub Actions, build firmware, flash, or perform OTA. The hardware result above is recorded as user-reported, not independently reproduced in this documentation task.
- Maintenance rule: preserve the existing Gemini Live WebSocket lifecycle, setup gate, AUDIO response modality, Kore voice configuration, PCM playback pipeline, microphone path, wake control, and existing function-calling tools when changing text chat.

