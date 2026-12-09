# ChatAI TPIOS — Long-term Memory

## Flash layout

The current source partition table already reserves the selected memory region:

| Partition | Offset | Size |
|---|---:|---:|
| OTA 0 | `0x20000` | 3.5 MiB |
| OTA 1 | `0x3A0000` | 3.5 MiB |
| Long-term memory | `0x720000` | 896 KiB |
| Assets | `0x800000` | 8 MiB |

The `memory` partition label is mounted by LittleFS. Its existing data subtype is retained; the LittleFS component selects the partition by label and accepts a data partition independently of the subtype. This avoids an unnecessary partition-table rewrite.

## Storage behavior

- LittleFS component: `joltwallet/littlefs==1.23.4`.
- Mount point: `/memory`; data file: `/memory/records.json`.
- The store supports curated `fact`, `preference`, `summary`, and `event` records with a unique key.
- Limits: 64 records, 64 KiB serialized document, 64-byte key and 768-byte value.
- Writes use a temporary file followed by rename so an interrupted update leaves the previous committed file available.
- No audio or unbounded conversation transcripts are stored.
- Records carry source (`conversation`, `manual`, or `legacy`) plus creation/update Unix timestamps. If device time is not synchronized, timestamps remain zero and the Web Admin labels them as unavailable; memory persistence does not depend on clock synchronization.

## Data-preservation rules

The mount configuration always sets `format_if_mount_failed=false`.

If mounting fails, firmware reads the entire 896 KiB partition:
- If every byte is erased (`0xFF`), it performs the one-time initial format and retries the mount.
- If any data exists, it refuses to format, erase, or overwrite the partition and leaves memory unavailable for that boot.
- If the partition is absent or has different geometry, it remains disabled.

OTA writes only the inactive application partition; this memory partition is outside both OTA slots. No OTA upload/flash handler, OTA UI flow, or partition-table code is changed. The Web Admin receives a separate memory-management panel and API.

## API

`LongTermMemory::Initialize()` is called during board initialization. The public C++ API provides:

- `Remember(value)` — generates a deterministic key and reuses normalized-equivalent existing records for repeated AI memories.
- `Upsert({key, kind, value})` — retained for Web Admin edits and compatibility.
- `ReadAll(records)`
- `Search(query, matches)` — Vietnamese diacritic folding, day/month formats and month-only lookups.
- `GetRecallStatus(status)`
- `Remove(key)`
- `GetStats(total_bytes, used_bytes)`
- `IsReady()`

Gemini Live is the active protocol in the current firmware source. Its session setup declares `remember_memory` and `search_memory` function tools; `GeminiLiveProtocol` handles incoming `toolCall` events and returns matching `toolResponse.functionResponses` to the same live session. The system instruction requires a save tool call for explicit remember requests and a search tool call before answering questions about previously saved information. The board also retains the two XiaoZhi MCP tools (`memory.remember` and `memory.search`) for the upstream MCP path. Both paths use the same persistent store. No audio or full conversation transcript is archived. The Web Admin exposes `GET/POST /api/memory` for listing, manual upsert, and delete. Recall telemetry is kept in RAM for the current boot only. The memory panel loads on entry or explicit refresh; it does not poll the LittleFS record file.

## Device migration check

The partition CSV is used to generate `partition-table.bin`, but the existing release workflow publishes only an application-only OTA BIN. An application-only OTA update does not rewrite the physical partition table. The physical table has not been read back from the device in this change.

- Expected OTA slot capacity with the new table: 3,670,016 bytes.
- Historical old-table value: 4,128,768 bytes.

If the device still reports the old capacity, the physical partition table has not been migrated and the `memory` partition will remain unavailable. **Do not flash only the new partition-table binary onto a device still running the old layout**: the OTA slot offsets move, so the bootloader may no longer find the running image at the new slot address. A migration must coordinate the new partition table, a firmware image written to its new slot, and valid OTA boot-selection metadata while preserving NVS, Prompt Store, and Assets. That recovery package/procedure is not part of this commit. Do not erase the full flash to perform this migration.
