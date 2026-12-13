# OTA Baseline

## Protected design

The station-mode `POST /api/ota` handler streams an application-only ESP-IDF BIN to the inactive OTA app partition. It checks that the inactive partition exists and can hold the image, writes the image, validates it with `esp_ota_end()`, selects it with `esp_ota_set_boot_partition()`, then restarts. The Web Admin page accepts BIN or ZIP; ZIP extraction is performed in the browser, then only the extracted BIN is sent.

## Firmware 106 release and artifact verification

- Actions workflow #144 (`49070551901`) completed successfully from source commit `4db5ef7d032d73bd7d1adfe269ffedead7d78dd6`.
- Artifact `chatai-tpios-106` was downloaded and inspected.
- Artifact ZIP contains exactly one file: `chatai-tpios-106.bin`, 2,893,616 bytes.
- BIN SHA-256: `18495a1ce60f1d97d02b99e706e8d101321765f21a8beae709ce422b2cad5e1f`.
- ESP-IDF app descriptor inside BIN reports version `106`, project `xiaozhi`, IDF `v6.1`.
- Release ZIP `chatai-tpios-106.zip` is 2,893,754 bytes and its API digest is `sha256:aa0b39439704d061d4d8b154b86a0df166e750a022a64b8a3ed631f6b8201b24`.
- Release: https://github.com/Truongpink/esp32-claude/releases/tag/chatai-tpios-106
- The user has confirmed that firmware 106 is installed. A current post-install Web Admin snapshot has not yet been independently checked in this audit.

## Binary overlay markers

The extracted BIN contains the strings `ICT-7`, `pool.ntp.org`, `SNTP initialized and started`, and `CHUA DONG BO GIO`. This supports that the timezone, SNTP and flip-clock code paths were linked into the firmware image. It does not prove that the clock is visible or rendered correctly on the physical OLED.

## Partition and status model

Web Admin reports the running and boot partitions from ESP-IDF OTA APIs. The OTA upload handler chooses `esp_ota_get_next_update_partition(nullptr)`; it must be the inactive OTA app partition, not the currently running partition.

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
