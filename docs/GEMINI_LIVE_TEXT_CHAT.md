# Gemini Live — Web Admin text chat

> Technical record of the text-chat interface that sends typed messages into the existing Gemini Live session on ChatAI TPIOS ESP32-S3.
>
> Implementation commit: `c53400674d1138f2b7a403cb53865a59125142a5`.
> Related baseline: [Gemini Live Baseline](baseline/GEMINI_LIVE_BASELINE.md).
> Scope: documentation of the existing implementation. This document does not claim a new firmware build or hardware test.

## 1. Purpose

The Web Admin provides a way to type a message from an iPhone or another browser on the device's local network and send it to the Gemini Live session already running on the ESP32.

This is an additional input method. It does not replace voice interaction, create another Gemini session, or add an external backend.

## 2. User flow

1. Open the ESP32 station-mode Web Admin.
2. Open the Gemini settings area.
3. Press the existing **Đánh thức Gemini** button and wait until the Live session is ready.
4. Type a message in the text field and press **Gửi** or Enter.
5. The browser displays the user message and Gemini's assistant transcription. Gemini's audio response continues through the existing speaker path.

The send control is enabled only when the server reports that the Gemini Live session is ready.

## 3. Request and response path

```text
iPhone / Web Admin
  ├─ POST /api/gemini/chat  { "message": "..." }
  │      ↓ same-origin validation, size checks, OTA guard
  │  GeminiChatHandler
  │      ↓
  │  GeminiLiveProtocol::SendUserTextMessage()
  │      ↓
  │  Gemini Live WebSocket
  │      └─ clientContent.turns[].parts[].text
  │
  └─ GET /api/gemini/chat
         ↓
     messages + pending assistant text + session_ready
         ↑
     Gemini outputAudioTranscription
         ↓
     Web Admin transcript
```

### POST /api/gemini/chat

- Accepts a JSON object with a UTF-8 `message` string.
- Requires a same-origin browser request.
- Rejects requests while OTA is busy.
- Requires a non-empty message of at most 1,024 bytes.
- Requires the Gemini Live session to be ready; otherwise returns a conflict response instructing the user to wake Gemini and wait for connection.
- On acceptance, returns HTTP `202 Accepted`.

### GET /api/gemini/chat

Returns:
- `messages`: bounded transcript entries containing `role`, `text`, and `time_ms`.
- `pending`: assistant transcription accumulated for the current unfinished turn.
- `pending_time_ms`: timestamp for the pending assistant text.
- `session_ready`: whether the active Gemini Live session is ready to accept text.

Both endpoints are same-origin Web Admin routes.

## 4. Gemini Live protocol integration

`GeminiLiveProtocol::SendUserTextMessage()` sends the text through the active protocol instance. It builds a Gemini Live `clientContent` payload with:
- one user turn;
- one text part;
- `turnComplete: true`.

The method refuses empty or oversized text and requires an active, ready Live session. The payload is sent over the already-established Gemini Live WebSocket.

The existing setup continues to request AUDIO response modality and enables `outputAudioTranscription`. The text transcript is therefore an additional representation of Gemini's response; it does not switch the session to text-only output. Existing audio output and speaker playback remain in place.

## 5. Transcript storage and limits

The Web Admin transcript is a short-lived UI conversation buffer, not persistent memory.

| Item | Current behavior |
|---|---|
| User message limit | 1,024 bytes, enforced by firmware |
| Browser input limit | 300 characters |
| Transcript capacity | Up to 20 messages |
| Assistant pending buffer | Up to 4,096 bytes |
| Storage | RAM only |
| Reboot behavior | Transcript is cleared |
| Persistent memory | Separate LongTermMemory subsystem |

When the transcript reaches its message limit, the oldest entry is removed to make room for a new one. Assistant text is accumulated while the response is in progress and committed as an assistant transcript entry when the turn completes.

## 6. UI behavior

The Gemini settings area contains:
- the existing wake button and its status message;
- a scrollable transcript showing user and Gemini messages;
- a text input and **Gửi** button;
- a status line describing readiness or send errors.

The browser polls the chat endpoint through the existing UI refresh logic. It displays pending assistant text while a response is still being produced. Enter submits the current message.

## 7. Safety and compatibility constraints

When maintaining this feature:
- Reuse the active Gemini Live session; do not create a parallel session.
- Keep same-origin checks on both chat endpoints.
- Keep the OTA-busy guard on message submission.
- Preserve message and transcript bounds.
- Do not expose the Gemini API key in chat responses or browser state.
- Preserve the existing wake control and Gemini session lifecycle.
- Preserve AUDIO response modality, Kore voice setup, PCM receive/playback, microphone uplink, and existing Gemini function-calling tools.
- Keep chat history RAM-only unless a separate, explicitly designed persistence change is approved. Do not conflate chat transcript with LongTermMemory.

## 8. Source map

| File | Responsibility |
|---|---|
| `firmware/board/chatai-tpios/web_admin.html` | Chat UI, send action, transcript rendering and refresh |
| `firmware/board/chatai-tpios/web_admin_server.cc` | Chat HTTP handler, bounded RAM transcript and assistant text accumulation |
| `firmware/board/chatai-tpios/web_admin_server.h` | Web Admin chat transcript interface |
| `firmware/protocols/gemini_live_protocol.cc` | Text-turn serialization, WebSocket send and assistant output transcription |
| `firmware/protocols/gemini_live_protocol.h` | Public interface for sending user text to the active Live session |
| `docs/WEB_ADMIN.md` | Station-mode endpoint and chat behavior reference |
| `docs/baseline/GEMINI_LIVE_BASELINE.md` | Gemini Live baseline and compatibility requirements |

## 9. Evidence classification

- **VERIFIED IN SOURCE:** the endpoint handlers, input bounds, RAM transcript limits, WebSocket text-turn payload, AUDIO setup modality, and output transcription integration are present in the current source files listed above.
- **USER-REPORTED:** after deploying the firmware, the user confirmed that typed chat works on the physical ESP32 device.
- **NOT TESTED IN THIS DOCUMENTATION CHANGE:** no build, workflow, flash, OTA, or independent hardware reproduction was performed.

## 10. Implementation history

The feature was added in commit `c53400674d1138f2b7a403cb53865a59125142a5`. The implementation added the Web Admin chat UI and same-origin chat endpoints, then connected text input to the active Gemini Live protocol session while retaining audio output.
