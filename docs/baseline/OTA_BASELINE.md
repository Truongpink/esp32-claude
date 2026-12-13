# OTA Baseline

## Protected design

The station-mode `POST /api/ota` handler streams an application-only ESP-IDF BIN to the inactive OTA app partition. It checks that the inactive partition exists and can hold the image, writes the image, validates it with `esp_ota_end()`, selects it with `esp_ota_set_boot_partition()`, then restarts. The Web Admin page accepts BIN or ZIP; ZIP extraction is performed in the browser, then only the extracted BIN is sent.

## Current release/runtime reconciliation — 2026-12-13

- Latest successful build: firmware 106, Actions run #144 (`49070551901`).
- Source commit: `4db5ef7d032d73bd7d1adfe269ffedead7d78dd6`.
- Release: [ChatAI TPIOS 106](https://github.com/Truongpink/esp32-claude/releases/tag/chatai-tpios-106).
- Release ZIP: `chatai-tpios-106.zip`; exactly one application-only BIN inside.
- Device status supplied by the user still reports firmware 102, file `chatai-tpios-102.bin`, running `ota_1`, OTA state valid.
- Thus firmware 106 is built and published but is not yet confirmed installed on the device.

Firmware 102 was produced by successful workflow run #140 (`48994349913`) from source commit `6c31b4e4ff63a75ce01a285c83a2ddafb212b519`. Do not interpret the published 106 artifact as the device's active firmware.

## Partition and status model

Web Admin reports the running and boot partitions from ESP-IDF OTA APIs. The OTA upload handler chooses `esp_ota_get_next_update_partition(nullptr)`; it must be the inactive OTA app partition, not the currently running partition. The supplied runtime snapshot had `ota_1` running, so `ota_0` was the expected inactive target for that snapshot.

Do not confuse:
- workflow version reservation,
- artifact upload completion,
- Release publication,
- browser upload progress,
- image validation/flash completion,
- boot target selection,
- successful reboot and self-confirmation.

## Firmware artifact contract

- Actions artifact: `chatai-tpios-<version>`; artifact download contains the BIN directly.
- Release asset: `chatai-tpios-<version>.zip`; contains exactly one application-only BIN.
- BIN filename: `chatai-tpios-<version>.bin`.
- Do not upload merged USB-flash images through OTA.

## Required OTA lifecycle states

1. Upload received.
2. Format/size validation.
3. Inactive partition write.
4. Image verification.
5. Boot target selection.
6. Reboot.
7. New image startup validation and confirmation.

## Recovery and data preservation

Preserve the inactive-slot update model, previous bootable slot, partition layout, NVS and user configuration. Never erase the whole flash as routine OTA recovery. Do not claim rollback works for all failures without confirming bootloader rollback configuration and target behavior. Do not treat HTTP success as proof that the new image booted.
