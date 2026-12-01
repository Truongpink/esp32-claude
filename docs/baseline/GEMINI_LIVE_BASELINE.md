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
