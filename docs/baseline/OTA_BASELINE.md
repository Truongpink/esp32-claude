# OTA Baseline

## Protected design

The station-mode `POST /api/ota` handler streams an application-only ESP-IDF BIN to the inactive OTA app partition. The source uses ESP-IDF OTA APIs, checks image validity and selects the new boot partition after validation. The upload page accepts BIN or ZIP; ZIP extraction is performed in the browser, then only the extracted BIN is sent.

## Partition and status model

Historical device response supplied by the user:
```json
{"build_number":68,"build_marker":"CHATAI_BUILD_NUMBER=68","running_partition":"ota_1","ota_target":"ota_0","ota_max_bytes":4128768,"installed_firmware":"ChatAI-TPIOS-68.bin"}
```
This is historical evidence for the diagnostic fields, not a statement of current v15 runtime values.

The current code reports actual firmware metadata and partition state. Do not confuse:
- workflow version reservation,
- artifact upload completion,
- browser upload progress,
- image validation/flash completion,
- boot target selection,
- successful reboot and self-confirmation.

## Firmware artifact contract

- Actions artifact: `chatai-tpios-<version>`; archive download contains the BIN directly.
- Release asset: `chatai-tpios-<version>.zip`; contains exactly one application-only BIN.
- BIN filename: `chatai-tpios-<version>.bin`.
- Do not upload merged USB-FLASH images through OTA.
- Workflow v15 produced artifact size 2,473,176 bytes; artifact digest is recorded in [Firmware version/build](FIRMWARE_VERSION_BUILD.md).

## Recovery and data preservation

Preserve the inactive-slot update model, previous bootable slot, partition layout, NVS and user configuration. Never erase the whole flash as routine OTA recovery. Do not claim rollback works for all failures without confirming bootloader rollback configuration and target behavior. Do not treat HTTP success as proof that the new image booted.

## Required OTA lifecycle states

1. Upload received.
2. Format/size validation.
3. Inactive partition write.
4. Image verification.
5. Boot target selection.
6. Reboot.
7. New image startup validation and confirmation.

The existing [OTA-first policy](../OTA_FIRST_POLICY.md) is mandatory. Firmware 15 is build-verified; this audit did not perform an OTA or read back device partition state.
