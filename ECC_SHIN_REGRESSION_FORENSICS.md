# ECC Shin — Stable Baseline First / Regression Forensics

## Mandatory engineering rule

When a previously working feature fails after a new feature is introduced, investigate the regression against the last known-good source baseline before changing code or requesting more logs.

**Stability takes priority over feature expansion.** Do not infer causality from timestamps or a short runtime log. Identify the first source change that altered the working execution path, explain the mechanism, and distinguish proven facts from hypotheses.

## Required workflow

1. Record the exact known-good commit and the current branch HEAD.
2. Compare the complete commit range and identify every changed file.
3. Build a chronological list of commits affecting the failing feature and its dependencies.
4. Trace the complete runtime path, including construction, resource allocation, configuration generation, transport, protocol handshake, callbacks, and teardown.
5. Compare the before/after implementation at function and data-structure level.
6. Identify the earliest behavior-changing commit. Use per-commit comparison or bisect where necessary.
7. State the evidence: commit SHA, file, function, changed behavior, and technical mechanism.
8. Separate confirmed defects from plausible contributors and unknowns.
9. Restore the known-good behavior first. Keep the new feature isolated and disabled from the stable core.
10. Reintroduce the new feature only as a separately reviewable change, with an explicit opt-in and regression validation.
11. Never claim runtime success based only on source inspection or a successful build; require device validation.

## Evidence record: ChatAI TPIOS Gemini Live regression

- Known-good baseline selected for this recovery: `e48dac5965caeb5088a658c4ceba6edfbd45eaa5`.
- At the baseline, `GeminiLiveProtocol::SendSetup()` sent only the model, audio response modality, Kore voice configuration, and system instruction. The constructor created the setup event group only; no ECC worker, ECC queue, Function Calling, Google Search, session resumption, or context-window compression was part of the Gemini core.
- Commit `e26836b75a785b441b1100d9f138ac5824fd660d` introduced ECC client integration and Function Calling declarations into Gemini Live setup.
- Commit `f498f5c1e8d3d4fbbfb851de8dd2365ccb5ea287` added a FreeRTOS ECC worker/queue and session-handle persistence/resumption. It also introduced `sessionResumption` and `contextWindowCompression` into the Gemini setup when ECC is configured.
- Commit `23b5b9ebd3061f87899bca9f5e1c3a8b5170dd92` introduced native Google Search. Its initial implementation put `googleSearch` and ECC `functionDeclarations` into the same `setup.tools` array when both feature conditions were true. This is a confirmed incompatible combination for the Gemini API configuration used here.
- Google Search/ECC mutual exclusion was later added in commit `ffb8cb21c831fe45a0e11d83fe0751e6693a6278`. That removes the mixed-tool-family defect, but it does not remove ECC worker creation or the ECC-conditioned session-resumption/context-compression fields.
- The device diagnostic excerpt only established that the WebSocket handshake succeeded and setup failed before `setupComplete`. It did not include a server error payload or a verified installed commit/build marker. Therefore it does not prove which remaining setup field caused that particular runtime failure.

## Recovery decision

Restore `firmware/protocols/gemini_live_protocol.cc` and `firmware/protocols/gemini_live_protocol.h` exactly to the known-good baseline. Remove `ecc_shin_client.cc` from the firmware component's compile list in `scripts/apply_upstream_patches.py`. Keep the ECC client source/backend separate for later integration; do not let its worker, declarations, or session lifecycle run in the Gemini core.

Google Search is intentionally detached from the core setup for this recovery. Do not reinsert `googleSearch` into the stable setup as an unreviewed patch. Design and validate it as an independent opt-in integration after the restored audio conversation path is verified on the device.

## Review checklist for future feature additions

- Does the baseline path remain byte-for-byte/configuration-equivalent when the feature is disabled?
- Does the feature allocate tasks, queues, mutexes, buffers, or network clients during core construction?
- Does it add fields to the core handshake/setup message?
- Can it change model selection, system instructions, timing, or retry behavior?
- Are mutually incompatible API tool families being combined?
- Can the feature fail without taking down core conversation?
- Is there a per-commit regression test or a documented manual device test?
- Are conclusions supported by source diffs and runtime evidence separately?

## Governance

Use one concern per commit where practical. Preserve the user's branch/build/OTA permissions. Do not run GitHub Actions, builds, flashing, or OTA unless explicitly authorized. Do not revert unrelated files or rewrite the repository history.
