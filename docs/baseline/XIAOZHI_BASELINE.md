# XiaoZhi Baseline

## Upstream pin

Repository preparation fetches XiaoZhi ESP32 commit `4de00aed740595a8713b01f8332b9b2cf30685bc` (v2.6.0). Do not silently float to upstream main or update the pin as part of an unrelated change.

## Role in ChatAI TPIOS

XiaoZhi supplies the underlying application, board abstractions, audio service, AFE/Opus pipeline, Wi-Fi provisioning, HTTP/mDNS foundations and protocol interface. ChatAI adds a board overlay, Web Admin, Gemini Live protocol and narrow audio bridge patches.

## Audio behavior

Default XiaoZhi audio path:
1. AudioInputTask reads mic frames at 16 kHz.
2. Audio engine/AFE processes frames.
3. OpusCodecTask encodes outgoing audio.
4. Incoming XiaoZhi audio packets are decoded by Opus and sent to speaker playback queue.

Gemini PCM mode is an optional path; keep original Opus queues and behavior intact when Gemini mode is disabled.

## User-confirmed interaction baseline

- BOOT short press starts/enters chat/listening behavior; it is not a simple start/stop toggle in the desired conversational flow.
- After the user speaks, the device waits briefly, responds, and returns to listening for continued conversation.
- BOOT long press (2 seconds) opens Wi-Fi setup mode per current board source.
- PTT/touch GPIO43 uses press-down to start listening and release to stop listening in source.

User previously confirmed XiaoZhi server online and voice conversation functioning. Do not replace this behavior without an explicit requirement and a regression plan.
