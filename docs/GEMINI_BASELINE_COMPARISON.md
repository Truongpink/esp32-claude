# Gemini Live baseline comparison

## User-confirmed working reference

The user identified GitHub Actions runs #52 and #53 as the Gemini implementation reference, with the PSRAM configuration being the known issue addressed in the next firmware build.

| Reference | Commit | Relevant source evidence |
|---|---|---|
| Actions #52 | `5b7045071c30ac995703f7d6d4b55b7c530f4bf8` | `firmware/standalone/main/gemini_live_client.cpp` blob `18d029bdc04d7edd4e24d0392f776541d3be21f0` |
| Actions #53 | `551cb4313367d89e853673606bc410154a45075f` | Same Gemini client blob SHA |
| PSRAM correction / Actions #54 | `fd603e606400972a1ee1cab3eab96d980981d244` | Same Gemini client blob SHA |

The exact same `gemini_live_client.cpp` blob was present at all three reference commits. This confirms that the Gemini client logic was preserved across those builds while the PSRAM correction was made separately.

## Behaviors in the working reference

The original standalone client:

- Used model `gemini-3.8-live`.
- Connected to the Gemini Developer API raw WebSocket endpoint with the API key in the `?key=` query parameter.
- Built the setup envelope with `models/gemini-3.8-live`, AUDIO response modality, speech configuration and system instruction.
- Used `Kore` as the default voice and the Vietnamese ChatAI TPIOS system prompt.
- Waited for a valid `setupComplete` message before marking the session ready.
- Treated WebSocket control frames separately: CLOSE (0x8), PING (0x9), and PONG (0xA).
- Reassembled fragmented data messages using opcode, payload offset, payload length and FIN state.
- Accepted both text (0x1) and binary (0x2) data-message types as possible JSON envelopes, then parsed the complete message. It did not fail the session merely because the WebSocket binary flag was set.
- Bounded incoming message size and reset partial assembly on invalid offsets or lengths.

## Current XiaoZhi-overlay implementation compared with the reference

The current implementation is a port into XiaoZhi's `AudioService` and the `78/esp-ml307` WebSocket wrapper, rather than a line-for-line reuse of the standalone client.

- The WebSocket wrapper itself reassembles fragmented data messages before invoking `OnData(data, size, binary)`.
- The Gemini callback parses complete JSON objects for both text and binary messages. An unrecognized non-JSON binary message is ignored with a one-time diagnostic, matching the original client's tolerant behavior.
- The standalone reference used an 8 KiB complete-message bound and a separate 6,000-byte Base64 audio-chunk bound. The overlay initially used a 64 KiB message bound, was temporarily widened to the shared WebSocket ceiling, then was reduced to 8 KiB. Device diagnostics now show that the 8 KiB application guard is the exact rejection point after `setupComplete`. The overlay therefore restores the previously used bounded 64 KiB JSON-envelope limit while retaining the proven 6,000-byte per-audio-chunk cap. The shared WebSocket wrapper reassembles fragmented data messages and has a generic 256 KiB ceiling; the Gemini callback receives the complete message and its text/binary type, not individual frame FIN/offset metadata.
- The setup gate waits for `setupComplete`; the timeout has been restored to the original 20-second window.
- The original standalone WebSocket client also sent client Ping frames every 20 seconds. The current shared wrapper handles server Ping/Pong control frames and exposes an explicit `Ping()`, but does not schedule periodic client Ping frames. This is a possible long-idle session difference, not the cause established for the immediate setup failure; it is left for a separate, hardware-verified change.
- The setup payload now matches the known-good baseline fields: AUDIO response modality, speech voice configuration and system instruction. Unused empty transcription-config objects were removed to avoid introducing unsupported or unnecessary setup fields.
- The current implementation had regressed from the reference on authentication: it had moved the API key from the documented `?key=` query parameter to an `x-goog-api-key` WebSocket header. The original working reference used the query parameter.
- The upstream WebSocket library logs the request path at debug level. The existing build patch in `scripts/patch_wifi_portal.py` redacts query strings, so restoring the documented query parameter does not expose the API key in that debug log.

## Oversized incoming-message correction

The Web Admin event `ws_message_oversized` is emitted by the Gemini callback when the complete, reassembled JSON message exceeds the application-level limit. The corresponding `protocol_failure` is the deliberate teardown after that guard; it is not evidence of a failed handshake, setup, or fragmented-frame parser.

The correction sets the Gemini JSON envelope ceiling to 64 KiB (a previously used project value, still below the shared WebSocket transport's 256 KiB hard ceiling). The standalone baseline's 6,000-byte Base64 audio bound was subsequently found too restrictive for larger Live audio parts; the current overlay now allows a bounded 48 KiB Base64 audio part, still constrained by the complete 64 KiB JSON envelope. Messages between 8 and 64 KiB are parsed normally. A one-time `ws_large_message` diagnostic records complete message size, text/binary type, and internal-heap/PSRAM free space before parsing and after message handling. A message above 64 KiB is rejected with its size, limit, message type, and free/largest heap-block metrics. No raw JSON, audio, or credentials are logged.

The shared WebSocket callback does not expose each physical frame's FIN bit, offset, or individual frame length: those are consumed by the wrapper while it reassembles the complete message. This change deliberately leaves that shared transport and its fragmentation logic untouched. Runtime message size and memory behavior still require confirmation on the user's hardware; no build or OTA was run.

## Model catalog policy

The Web Admin model selector now requests the account's available models from Google's `GET /v1beta/models` endpoint and intersects that response with the official Free Tier Live model catalog. It only displays models whose returned `supportedGenerationMethods` includes `bidiGenerateContent`.

The official pricing page currently groups these Live models under Free Tier:

- `gemini-3.8-live`
- `gemini-3.8-live-extended-thinking`
- `gemini-3.1-flash-live-preview`

The API's model-list response does not report pricing or guarantee the user's remaining quota. Free Tier status is therefore based on Google's published pricing metadata; actual quota and availability remain account/project dependent. Translation-only and transcription-only models are excluded from the general voice-chat selector.

## Current diagnosis and remaining verification

The strongest source-level regression found for the supplied failure sequence is the change from query-string authentication in the user-confirmed working baseline to header authentication in the current overlay. The code has been restored to the documented query-string authentication, with URL query redaction retained in the build patch. The setup timeout, default voice and default Vietnamese system instruction have also been aligned with the working reference.

A separate UI/storage difference was observed but deliberately not mixed into this connection fix: the original standalone version supported a much larger file-backed system prompt, while the current overlay limits the Web Admin prompt to 1,024 characters and stores it in NVS. This does not explain the WebSocket setup failure and should be handled as a separate change.

This is a source-level correction, not proof of runtime recovery. No GitHub Actions workflow, firmware build, flash or OTA operation was run. Hardware confirmation still requires the user to build and install the firmware, then verify that the device receives `setupComplete` and enters the ready/listening state.


## Gemini playback continuity follow-up

The current PCM bridge patch now gives the playback queue 24 × 60 ms slots (up to 1.44 s), and `PushPcmPlayback()` rejects a new chunk if full rather than evicting previously queued speech. Gemini protocol diagnostics now report per-turn decoded PCM samples, nominal duration at 24 kHz, queued samples and queue rejections; oversized Base64 parts and queue-full events have explicit diagnostics. The default and configured system instruction is supplemented with a Vietnamese slow-and-clear speaking directive without changing the Kore voice or PCM/I2S sample rate. This reduces known software-side loss paths but does not prove the subjective speech rate or sound quality until tested on the device.
