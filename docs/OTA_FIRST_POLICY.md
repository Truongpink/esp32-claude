# ChatAI TPIOS — OTA-FIRST Engineering Policy

**Status:** Mandatory project engineering policy  
**Repository:** Truongpink/esp32-claude  
**Protected deployment path:** Web Admin OTA on ESP32-S3 N16R8  
**Applies to:** Every firmware, Web Admin, networking, background-task, build, and configuration change.

## 1. Non-negotiable priority

OTA reliability is a release-critical system property, not an optional feature.

Priority order:
1. OTA integrity, reliability, and recovery
2. Device bootability and system stability
3. Preservation of existing user configuration and data
4. Existing product functionality
5. New functionality and optimization

No feature, refactor, UI improvement, or optimization may knowingly reduce OTA reliability. The goal is highly reliable, recoverable OTA operation. Absolute 100% success under every power, network, hardware, or environmental failure cannot be guaranteed; engineering must prevent avoidable failures and preserve a recovery path.

## 2. OTA protected boundary

Treat the complete OTA lifecycle as protected:
- Web Admin firmware upload UI and upload transport
- HTTP server routes, request handling, and upload callbacks used by OTA
- Firmware reception, size checks, validation, and flash writing
- OTA partition selection and otadata handling
- Boot partition selection, image verification, first boot, and rollback/validity confirmation
- Partition table, bootloader assumptions, flash offsets/sizes, and image format
- Any task, lock, buffer, heap/PSRAM allocation, Wi-Fi operation, or watchdog behavior that can affect OTA
- Firmware artifact naming/version metadata and GitHub Actions packaging required to produce installable OTA images

Do not modify, refactor, replace, or bypass protected OTA components as incidental cleanup. A change directly required to repair or improve OTA is allowed only when its scope and risks are explicitly analyzed and the regression gate below is satisfied. Avoid unrelated OTA changes.

## 3. Mandatory pre-change impact assessment

Before changing any code or configuration, inspect and record:
1. Files, modules, tasks, routes, and shared resources touched.
2. Possible effects on CPU time, task priority, stack, heap, PSRAM, flash, locks, buffers, Wi-Fi, HTTP responsiveness, and watchdog timing.
3. Whether the change can block, starve, restart, or disconnect OTA upload/flash.
4. Whether it changes firmware size, image format, partition assumptions, boot behavior, NVS layout, or build artifacts.
5. Whether Web Admin polling, logs, scans, audio, Bluetooth, or background work can compete with OTA.
6. The smallest safe implementation and how to verify no OTA regression.

If impact cannot be understood sufficiently, stop and report the uncertainty. Do not proceed by guesswork.

## 4. Runtime isolation requirements

When OTA is in progress:
- OTA upload and flash operations take priority over nonessential background work.
- Avoid overlapping status/log polling and other HTTP requests that contend with upload handling.
- Do not start optional scans, heavy logging, audio processing, or memory-intensive work if they can interfere with OTA.
- Prevent concurrent upload attempts and unsafe writes to the same OTA state.
- Use bounded waits, explicit timeouts, clear error handling, and deterministic cleanup.
- Keep progress semantics truthful: browser upload progress is not proof of flash completion.
- Do not report success merely because the browser finished sending bytes or received an HTTP response.

New tasks/features using shared resources must be assessed for OTA-time behavior. Where appropriate, pause, defer, or reject that work while OTA is active.

## 5. Safe update and recovery behavior

The update lifecycle must distinguish:
1. Upload received
2. Image size and format validated
3. Image written to the inactive OTA slot
4. Written image verified
5. Boot target selected
6. Device rebooted into the new image
7. New image passed startup/self-validation and is confirmed valid

Web Admin must not collapse these stages into a misleading single success state.

Preserve the currently working firmware slot until the new image has booted and passed the platform validation/confirmation process. On failure, retain or restore a bootable known-good image wherever the ESP-IDF OTA/boot configuration supports it.

Never erase all flash as a routine OTA recovery action. Preserve NVS and user configuration. Do not change partition layout, offsets, sizes, or rollback configuration without documented compatibility and recovery analysis.

## 6. OTA regression gate — required before accepting a change

For every change, including changes outside OTA files, review:
- OTA upload route and transport remain intact.
- Upload requests cannot be accidentally aborted by status/log polling or unrelated requests.
- Flash write, image validation, and boot-selection paths remain unchanged unless explicitly in scope.
- No new task, lock, memory pressure, or long critical section can starve OTA.
- Web Admin reports upload, write, validation, reboot, and confirmation states accurately.
- Firmware artifacts from the existing workflow remain valid OTA images for the device partition layout.
- Existing partition/NVS/configuration compatibility is preserved.
- The previous working firmware remains a recovery option.
- After update, the device can be reached and report the actually running firmware/version/partition.

Use available static inspection and tests. Source review alone is not proof of end-to-end OTA success. End-to-end confidence requires a real target-hardware update test, including post-reboot verification. If not run, state that clearly and do not claim OTA is proven.

If a required gate cannot be completed, mark the change **OTA validation pending** and disclose what remains unverified. Do not label it release-ready.

## 7. Change discipline

- Keep changes minimal and limited to the requested behavior.
- Do not make opportunistic refactors in OTA-protected code.
- Do not remove existing recovery mechanisms or user configuration.
- Do not introduce dependencies/background services without assessing OTA resource impact.
- Review the final diff for accidental changes to protected files and behavior.
- If a change creates unresolved material OTA risk, do not commit it as ready for deployment; explain the blocker and propose a safer alternative.

## 8. Repository and deployment permissions

- Work on main only; do not create another branch.
- Commit only necessary, reviewed changes.
- Do not run GitHub Actions, build jobs, Codemagic, flashing, or OTA deployment on the user's behalf.
- The user runs the workflow and installs firmware.
- Never claim a build, flash, OTA installation, or hardware test occurred unless it actually did.

## 9. Required change report

Every implementation report must include:
- Requested change and exact files modified
- OTA impact assessment (none / low / medium / high, with reasons)
- Protected OTA components inspected
- Regression checks actually performed
- Checks not performed and why
- Remaining risks and required hardware verification
- Commit SHA, if committed

## 10. Stop conditions

Stop before implementation when:
- The change may alter partition layout, bootloader, OTA write/validation/boot-selection logic, or NVS compatibility without sufficient evidence.
- OTA upload and unrelated HTTP/background work cannot be safely isolated.
- The proposed change could remove the only known-good recovery path.
- Required source, build configuration, or test evidence is unavailable.
- The OTA regression gate reveals a material unresolved risk.

**Final rule: OTA FIRST. Protect the update path before improving anything else. No feature is worth making the device un-updatable.**
