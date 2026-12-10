# ChatAI TPIOS — Wake Word implementation and engineering workflow

**Scope:** historical and technical record of the voice-keyword wake feature, from the initial disabled/manual-wake state through MultiNet6 integration, Assets packaging, validation, deployment and the user-reported working checkpoint.

**Repository baseline inspected:** `main`, HEAD `2d3766df4c67b619e288a4e9072519112aeb5dc5`.

## 1. Executive summary

ChatAI TPIOS uses Espressif ESP-SR **English MultiNet6** (`mn6_en`) as the command-word recognizer for voice wake. Four English commands are packaged in Speech Assets:

- `hi lily` → display label `Lily`, action `wake`
- `hey lily` → display label `Lily`, action `wake`
- `hello lily` → display label `Lily`, action `wake`
- `lily` → display label `Lily`, action `wake`

The recognizer is not a standalone keyword model embedded in the application BIN. The pinned XiaoZhi source loads the speech model list from the mounted Assets image; the build process generates a separate Assets BIN containing `index.json` and the ESP-SR model payload. The existing physical 8 MiB Assets partition is divided into two logical 4 MiB slots (A/B) so an update can be written and checked without erasing the active slot.

The build overlay patches the pinned XiaoZhi `CustomWakeWord` implementation to read the packaged phrase list and persistent per-phrase switches from NVS. The ESP32-S3 AFE pipeline feeds 16 kHz mono audio to MultiNet. A successful detection is passed through the AudioService callback and the Application event loop; the application then enters the normal connection/listening flow through its active protocol.

**USER-REPORTED checkpoint:** after installing the firmware and successfully updating Assets, the user reported: “Chạy ok đánh thức cũng được rồi.” This is evidence that the user exercised the installed device and found wake/activation working. It is not an independently reproduced test by the assistant.

## 2. Evidence classification and boundaries

| Label | What this document can establish |
|---|---|
| VERIFIED (repository/source) | The current `main` build scripts, overlay, NVS API, A/B layout, pinned upstream revision and upstream audio/event path described below. |
| USER-REPORTED | The user reported successful Assets operation and wake/activation after installing the updated firmware. |
| NOT TESTED by assistant | No Actions, firmware build, flash, OTA, microphone measurement, wake-accuracy test, endurance test or physical-device test was run by the assistant for this documentation task. |
| NOT CLAIMED | No measured false-accept/false-reject rate, recognition distance, microphone SNR, CPU load, exact RAM/PSRAM use or wake latency is claimed. |

Important distinction: the repository previously added a **manual Gemini wake button** at `POST /api/gemini/wake`, which reuses the BOOT event path. That feature is not voice-keyword recognition. The MultiNet6 work documented here is the separate microphone-driven voice Wake Word path.

## 3. Source-of-truth files

| File | Responsibility |
|---|---|
| `scripts/prepare_upstream.py` | Fetches the exact pinned XiaoZhi source and applies the board overlay and Assets/Wake Word patch scripts. |
| `scripts/apply_assets_ab_patch.py` | Adds logical A/B Assets mounting, patches `CustomWakeWord`, applies the MultiNet6 phrase configuration and changes generated Assets sizing to one 4 MiB slot. |
| `scripts/apply_upstream_patches.py` | Applies the ChatAI TPIOS board overlay and project-specific upstream changes. |
| `firmware/partitions/chatai-tpios-16m.csv` | Existing physical partition layout. The Wake Word implementation did not require a new physical partition. |
| `.github/workflows/build-firmware.yml` | Builds the application OTA artifact and the separate versioned Assets BIN; verifies the Assets image before publishing. |
| `firmware/board/chatai-tpios/web_admin_server.cc` | Wake configuration/status APIs and Assets upload/validation/switching. |
| `firmware/board/chatai-tpios/web_admin.html` | Web Admin phrase controls and Assets upload interface. Existing UI is protected; do not change without explicit approval. |
| `ECC-SHIN/PROJECT/ARCHITECTURE.md` | Architecture summary and implementation status. |
| `ECC-SHIN/PROJECT/PROGRESS.md` | Implementation history, failed build and follow-up corrections. |
| `ECC-SHIN/PROJECT/TECHNICAL-DECISIONS.md` | Stable technical decisions and invariants. |

The upstream source is fetched by the build script rather than committed as a mutable source tree. The exact pinned revision is:

- Repository: `78/xiaozhi-esp32`
- Commit: `4de00aed740595a8713b01f8332b9b2cf30685bc`

The preparation script refuses to patch an unexpected upstream revision.

## 4. How the implementation was developed

### Stage 0 — Existing manual wake path; voice phrase wake not yet enabled

The earlier Gemini Web Admin wake control added `POST /api/gemini/wake`. It validates same-origin requests, rejects busy/OTA states and calls the same event-driven transition used by the physical BOOT button. It is a remote/manual command, not a speech recognizer.

A subsequent read-only preflight added status information for the Assets partition and audio engine. At that stage the project notes explicitly recorded that voice keyword wake was not implemented: the pinned XiaoZhi code had a MultiNet CustomWakeWord path, but the project configuration did not yet package a verified English MultiNet model.

**Lesson:** a checkbox or list in Web Admin cannot recognize speech by itself. The model, phrase index, runtime loader, microphone feed and event callback must all be connected.

### Stage 1 — Select and configure the recognition model

The project selected ESP-SR English MultiNet6, model name `mn6_en`, with four Lily phrase variants. The build overlay adds these defaults to the generated XiaoZhi `sdkconfig.defaults`:

- `CONFIG_USE_CUSTOM_WAKE_WORD=y`
- `CONFIG_SR_MN_EN_MULTINET6_QUANT=y`
- `CONFIG_CUSTOM_WAKE_WORD="hi lily|hey lily|hello lily|lily"`
- `CONFIG_CUSTOM_WAKE_WORD_DISPLAY="Lily"`
- `CONFIG_CUSTOM_WAKE_WORD_THRESHOLD=20`
- `CONFIG_SEND_WAKE_WORD_DATA=n`
- `CONFIG_FLASH_DEFAULT_ASSETS=y`

The phrase builder changes the generated `index.json` from a single command to one record per pipe-separated phrase. Each record has an individual `command`, shared display text `Lily`, and action `wake`.

The patch also verifies that the selected MultiNet model files exist during Assets generation. It stops the build rather than silently producing an image without the requested model.

### Stage 2 — Package the model into Speech Assets

The recognizer obtains its model list through the XiaoZhi Assets/model loader. The relevant model metadata is included in `index.json` (including the MultiNet language and commands) and the referenced speech model file is stored in the packed Assets image.

The separate build artifact is named:

`chatai-tpios-assets-<version>.bin`

It is distinct from the application OTA ZIP. The OTA ZIP contains the application BIN only; the Assets BIN must be sent to the dedicated Assets updater, never to the firmware OTA endpoint.

Build-time verification checks the generated Assets image, including its packed structure, size bound, checksum and expected model/phrase metadata. A missing/invalid Assets image prevents release artifact preparation.

### Stage 3 — Preserve the existing Flash layout with logical A/B Assets

The physical partition table is intentionally unchanged. The existing 8 MiB `assets` partition is treated as two logical slots:

| Slot | Offset within Assets partition | Capacity |
|---|---:|---:|
| A | 0 | 4 MiB |
| B | 4 MiB | 4 MiB |

NVS namespace `assets_ab`, key `active` stores the selected slot (0=A, 1=B). At boot, the Assets patch validates the selected slot and can fall back to the other valid slot if the selected image fails checksum validation.

The dedicated `POST /api/assets` handler:
1. Requires same-origin Web Admin request and a valid BIN size (up to 4 MiB).
2. Acquires the firmware-operation lock and rejects conflicting audio/OTA operations.
3. Chooses the inactive slot; the active slot is not erased.
4. Receives the complete upload into PSRAM before beginning Flash erase/program operations.
5. Copies each write block into an internal-RAM staging buffer before `esp_partition_write()`.
6. Validates packed header, payload checksum, `ZZ` entries, `index.json`, `mn6_en` model metadata and the four required Lily phrases.
7. Switches the NVS active-slot selector only after validation succeeds, then restarts so the new Assets image is mounted.

The legacy in-place XiaoZhi Assets download path is disabled by the overlay so it cannot erase the currently mounted A/B slot.

### Stage 4 — Load phrase preferences from NVS

Web Admin provides a master Wake Word switch and individual switches for the four Lily phrase variants. The API is `/api/wake-word/config`:

- GET reads the persisted values.
- POST validates same-origin and idle-operation conditions, parses the JSON body and stores values in NVS namespace `wake_word`.
- Keys: `enabled`, `hi_lily`, `hey_lily`, `hello_lily`, `lily`.
- Defaults are enabled when a key has not yet been stored.
- The API response states that changes take effect after the ESP32 restarts.

At initialization, the patched `CustomWakeWord::ParseWakenetModelConfig()` reads the phrase commands from `index.json`, then reads the NVS settings:
- If master `enabled=0`, the command list is cleared.
- Otherwise, each phrase whose corresponding NVS flag is 0 is removed from the runtime command list.
- `Start()` only marks the detector running when the command list is non-empty.
- `FeedSamples()` returns without invoking MultiNet when the model/input is invalid or the command list is empty.

Follow-up corrections also ensure status reports the detector as not running when there are no enabled phrases, and prevent unnecessary MultiNet processing in that state.

### Stage 5 — Runtime audio-to-wake event path

The runtime path is based on the pinned XiaoZhi source at the exact revision above:

1. `Application::Initialize()` obtains the board AudioCodec, initializes AudioService and starts the audio service tasks.
2. On ESP32-S3, AudioService selects `AfeAudioEngine`.
3. AFE initialization inspects the loaded ESP-SR model list. If a MultiNet model is present, it creates `CustomWakeWord`, registers the detection callback and initializes MultiNet from the loaded model list.
4. The AFE processing task feeds processed mono audio frames to `CustomWakeWord::FeedMono()` while Wake Word detection is enabled.
5. `CustomWakeWord::FeedSamples()` appends samples to its input buffer and processes complete MultiNet chunks. When MultiNet returns `ESP_MN_STATE_DETECTED`, it maps the returned command ID to the configured phrase record.
6. For action `wake`, it stores the display phrase, stops the current detector run, clears the input buffer and invokes the registered callback.
7. AFE clears its wake-enabled state and calls AudioService's wake callback. AudioService clears its wake-running event bit and calls the Application callback.
8. Application posts `MAIN_EVENT_WAKE_WORD_DETECTED`; the main event loop handles it in the application task rather than performing protocol/state transitions inside the audio-processing callback.
9. When the device is idle, the application starts the wake invocation, moves through Connecting, opens the active protocol audio channel if needed, and enters the normal listening mode. The application also has explicit handling for wake detection while notifying, listening or speaking.

Conceptual flow:

```text
Speech Assets (index.json + mn6_en)
             |
             v
Assets / ESP-SR model loader
             |
             v
AfeAudioEngine + CustomWakeWord
             ^
             |
Microphone -> AudioCodec -> AudioService -> AFE -> mono PCM chunks
                                                |
                                                v
                                      MultiNet command detect
                                                |
                                                v
                                    command ID -> Lily phrase
                                                |
                                                v
                                  AudioService wake callback
                                                |
                                                v
                                Application event-group bit
                                                |
                                                v
                              Application wake/state handler
                                                |
                                                v
                                protocol channel + listening
```

This separates real-time recognition from higher-level application state changes. Do not move network/protocol work into the audio detection callback.

## 5. Build and deployment sequence for future reproduction

1. Start from the intended commit on `main`; inspect the current branch/HEAD and project guardrails.
2. Run the user-controlled GitHub Actions workflow. The workflow fetches the exact pinned XiaoZhi revision, applies the board overlay and Assets/Wake Word patch, then builds with ESP-IDF 6.1 for ESP32-S3.
3. Confirm the workflow's Assets verifier passes and both artifacts are published:
   - application-only `chatai-tpios-<version>.zip`
   - separate `chatai-tpios-assets-<version>.bin`
4. Install the application firmware using the normal Web Admin OTA process.
5. Upload the matching Assets BIN using the dedicated Assets updater, not the firmware OTA control.
6. Allow the ESP32 to restart and mount the selected Assets slot.
7. Open Web Admin and inspect status: Assets A/B active slot, wake engine/model availability, detector state and enabled wake phrase list.
8. Confirm master Wake Word and desired phrase switches are enabled. Save and restart if changed.
9. Test each enabled phrase from a quiet baseline, then test normal wake-to-listening and the normal conversation response. Repeat after a reboot to verify persisted settings and Assets selection.
10. Record the installed firmware version and Assets version together. Do not assume the firmware version alone identifies which Assets BIN is active.

### Suggested acceptance checklist

- [ ] Active Assets slot validates and the expected model table includes `mn6_en`.
- [ ] Web Admin reports the expected wake engine and enabled phrases.
- [ ] Each enabled phrase causes one wake transition.
- [ ] Disabled phrases do not trigger a wake.
- [ ] Master disable stops detector processing.
- [ ] Wake from idle enters the normal connection/listening path.
- [ ] Wake while listening/speaking follows the intended interruption/restart behavior.
- [ ] Settings persist after reboot.
- [ ] An interrupted/invalid Assets upload does not replace the active slot.
- [ ] Firmware OTA remains application-only and does not overwrite Assets or LongTermMemory.

## 6. Historical corrections and lessons

The following milestones are recorded in project memory and commit history:

- Initial state: manual Gemini wake button existed, but voice phrase recognition was explicitly recorded as not implemented because no verified English MultiNet model was packaged.
- MultiNet6 and logical A/B Assets were then implemented, with four Lily phrases and NVS controls.
- The first workflow attempt (#118, run ID `48520873237`) failed before artifact preparation because generated C++ passed mismatched integer types to `std::min`. Commit `5732550e461f0017a08d6ea0481e50e7f8007ee8` corrected the type conversion.
- Additional source review moved model metadata validation away from a large HTTP task stack allocation, improved bounded Assets I/O and corrected runtime status when all phrases are disabled. See commits `8ea48ac0226380b9acbf76f996bf05f0cc0ab9bd`, `dd03e450588bdf258fd08b0171a7b6cbd0f7bc14`, `17caa7fe2481e8d25df56c6b312cf0abed66bc8d` and `f8fd4219ab121ada99d46fa8040aec842db202ca`.
- The Assets upload initially failed intermittently. Runtime diagnostics did not prove the exact internal LWIP EIO origin. The stable correction stages the complete request in PSRAM first and only then performs Flash writes using an internal-RAM block buffer. Detailed history: [ASSETS_UPLOAD_TROUBLESHOOTING.md](ASSETS_UPLOAD_TROUBLESHOOTING.md).
- USER-REPORTED: after the final Assets upload correction and firmware installation, the user said Assets and wake/activation both worked.

Lessons:
- A model name in configuration is not proof the model is inside the actual Assets image; verify the packaged model metadata and binary.
- Keep application OTA and speech Assets as distinct artifacts and update paths.
- Never erase or write the active Assets slot during upload.
- Validate the complete new image before changing the NVS active-slot selector.
- Receive the HTTP upload fully before erasing/programming Flash; do not combine slow network reception with Flash operations in one receive loop.
- A UI status flag must reflect both detector availability and whether at least one phrase is enabled.
- Do not claim recognition accuracy, microphone performance or stability beyond the tests actually performed.

## 7. Known limits and next engineering work

- Exact ESP-SR model binary size and runtime memory footprint are not documented here because no verified build report was available for this review.
- The actual wake threshold is configured as 20 (the upstream custom-wake-word implementation normalizes the configured percentage); optimal sensitivity in the user's room has not been measured.
- No quantitative wake latency, detection range, false-trigger rate or missed-trigger rate has been measured.
- The user-reported successful wake checkpoint is not a long-duration stress test.
- Re-check current `main` before future work. The generated `xiaozhi-src` directory is prepared during the workflow; do not edit it as if it were a tracked source directory. Make persistent changes in the patch scripts or board overlay.
- Keep the user's stable voice-chat behavior, Web Admin baseline, OTA flow, physical partition table, A/B invariants and LongTermMemory partition unchanged unless a separately approved task requires otherwise.

## 8. References

- Pinned XiaoZhi source: [78/xiaozhi-esp32 @ 4de00aed740595a8713b01f8332b9b2cf30685bc](https://github.com/78/xiaozhi-esp32/tree/4de00aed740595a8713b01f8332b9b2cf30685bc)
- ChatAI TPIOS patch: [scripts/apply_assets_ab_patch.py](../scripts/apply_assets_ab_patch.py)
- Upstream preparation: [scripts/prepare_upstream.py](../scripts/prepare_upstream.py)
- Build workflow: [build-firmware.yml](../.github/workflows/build-firmware.yml)
- Assets troubleshooting: [ASSETS_UPLOAD_TROUBLESHOOTING.md](ASSETS_UPLOAD_TROUBLESHOOTING.md)
