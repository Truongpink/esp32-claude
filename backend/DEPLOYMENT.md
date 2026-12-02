# ECC Shin — deployment and verification guide

This guide describes the operator-controlled steps needed to activate the existing ECC Shin integration. It does not deploy services, modify Supabase, build firmware or flash the ESP32.

## 0. What is and is not ready

Already in the repository:

- Backend routes: health, device authentication, tool execution, persistent memory and session-handle lifecycle.
- Device authentication: SHA-256 digest comparison and 15-minute HS256 JWT.
- Tool adapters: `web_search`, `gold_price`, `fuel_price`, `memory_read`, `memory_save`.
- Supabase migrations: core schema, memory-tool audit/index update, and uniqueness constraints for per-device sessions and deduplicated memory.
- Firmware bridge: ECC credentials in NVS, JWT refresh, HTTPS tool requests, Gemini Live function responses and memory declarations. Function Calls are processed on a bounded FreeRTOS worker queue; session-resumption updates are queued for backend persistence.

Still required before a real device call can succeed:

1. A Supabase project with all three migrations applied.
2. A Cloud Run service with required secrets/environment configured.
3. A device row provisioned in `public.devices`.
4. ECC backend URL, device ID and device secret saved to the ESP32.
5. A firmware build containing the current `main` commit, then a user-performed flash/OTA.
6. A valid official JSON feed URL for gold/fuel if those two tools are to return prices.

The first migration creates session and memory tables. The second enables memory-tool audit records and an index. The third deduplicates existing records and adds unique indexes required by per-device session and memory upserts.

## 1. Local checks (no cloud required)

Use Node.js 22+:

```sh
cd backend
npm install
npm run typecheck
npm test
npm run build
```

These commands have not been run as part of this repository review. The existing tests cover credential hashing, tool request validation, price-feed validation with mocked HTTP responses, and memory-content safety. They do not yet provide full route-level or hardware end-to-end coverage.

To start the backend locally, provide the required environment variables:

```sh
export SUPABASE_URL="https://YOUR_PROJECT.supabase.co"
export SUPABASE_SERVICE_ROLE_KEY="LOCAL_TEST_SERVICE_ROLE_KEY"
export JWT_SECRET="at-least-32-random-characters"
export GEMINI_API_KEY="YOUR_GEMINI_API_KEY"
npm run dev
```

`SUPABASE_URL`, `SUPABASE_SERVICE_ROLE_KEY` and `JWT_SECRET` are required at process startup. `GEMINI_API_KEY` is required for web search. `GEMINI_SEARCH_MODEL` defaults to `gemini-2.5-flash`.

## 2. Create the Supabase schema (approval required)

Do not apply this to production until explicitly approved.

1. Open the intended Supabase project.
2. Open SQL Editor.
3. Review and run `supabase/migrations/202612020001_ecc_shin_core.sql` once.
4. Review and run `supabase/migrations/202612020002_ecc_shin_memory_sessions.sql` once.
5. Review and run `supabase/migrations/202612020003_ecc_shin_unique_memory_sessions.sql` once.
6. Confirm that these tables exist: `devices`, `conversation_sessions`, `memory_entries`, `tool_audit_logs`.
7. Confirm RLS is enabled. The migrations revoke table access from `anon` and `authenticated`, and grant it to `service_role`.

Keep the Supabase service-role key private. It belongs only in the backend secret store, never in firmware or Web Admin.

## 3. Provision one device

Generate a unique 32-byte random secret on a trusted computer. Do not send the plaintext secret in chat, commit it, or reuse it for another device.

Example on a machine with OpenSSL:

```sh
DEVICE_ID="chatai-tpios-01"
DEVICE_SECRET="$(openssl rand -hex 32)"
DEVICE_HASH="$(printf %s "$DEVICE_SECRET" | openssl dgst -sha256 | awk '{print $2}')"
printf 'Device ID: %s\nDevice secret (save privately): %s\nSHA-256 hash: %s\n' "$DEVICE_ID" "$DEVICE_SECRET" "$DEVICE_HASH"
```

In Supabase SQL Editor, insert the ID and hash (never the plaintext secret):

```sql
insert into public.devices (device_id, credential_hash, is_active)
values ('chatai-tpios-01', 'PASTE_64_CHARACTER_SHA256_HEX_HASH', true)
on conflict (device_id) do update
set credential_hash = excluded.credential_hash,
    is_active = true,
    updated_at = now();
```

Keep `DEVICE_SECRET` available privately for the device configuration step. If it is lost, generate a new secret and update the stored hash.

## 4. Deploy the backend to Cloud Run (approval and billing review required)

Cloud Run deployment may enable or use billable Google Cloud services, including Cloud Build and Artifact Registry. Do not proceed until the owner approves the project, billing and expected cost.

Before deployment:

- Select the intended Google Cloud project and a region close to the device, for example `asia-southeast1`.
- Ensure billing and the required Cloud Run / Cloud Build / Artifact Registry APIs are enabled only after approval.
- Store `SUPABASE_SERVICE_ROLE_KEY`, `JWT_SECRET` and `GEMINI_API_KEY` in Secret Manager.
- Use a high-entropy JWT secret of at least 32 characters.
- Do not put secret values in source code, command history, screenshots or repository files.

Build/deploy the `backend/` directory as the Cloud Run source. Configure:

| Setting | Value |
|---|---|
| Service | `ecc-shin` |
| Source | repository `backend/` directory |
| Runtime | Node.js 22 container from the included Dockerfile |
| `NODE_ENV` | `production` |
| `SUPABASE_URL` | Supabase project URL |
| `SUPABASE_SERVICE_ROLE_KEY` | Secret Manager reference |
| `JWT_SECRET` | Secret Manager reference |
| `GEMINI_API_KEY` | Secret Manager reference; required for web search |
| `GEMINI_SEARCH_MODEL` | Optional; defaults to `gemini-2.5-flash` |
| `GOLD_PRICE_SOURCE_URL` | Optional; leave unset until an approved official JSON feed is verified |
| `FUEL_PRICE_SOURCE_URL` | Optional; leave unset until an approved official JSON feed is verified |

The service must be reachable from the ESP32 over HTTPS. The current backend uses its own device-secret/JWT authentication, so the HTTP service endpoint is publicly reachable; protected tool routes still require a valid bearer token. Do not put the service-role key or JWT secret in public environment variables.

After deployment, record the HTTPS service URL. Check:

```sh
curl -i https://YOUR_CLOUD_RUN_URL/health
```

Expected process-health response:

```json
{"ok":true,"service":"ecc-shin-backend","status":"healthy"}
```

This endpoint checks only that the process is running; it does not prove Supabase authentication or tool execution works.

## 5. Configure the ESP32 through local Web Admin

1. Connect the phone to the same trusted private Wi-Fi as the ESP32.
2. Open `http://chatai.local` and open the **Gemini Live** settings panel.
3. In **ECC Shin · Kết nối bộ não mở rộng**, enter the HTTPS backend URL, device ID and device secret provisioned for this device.
4. Save the Gemini configuration. The secret is write-only: Web Admin never reads it back. To replace credentials, enter all three values again. To remove them, select the clear-credentials checkbox and confirm.
5. Keep the existing Gemini model, system prompt, API key and enabled state unchanged unless there is a separate reason to edit them.

The ESP32 Web Admin uses plain HTTP on the LAN. The device secret is therefore exposed to parties able to observe that local network traffic. Perform this step only on a trusted private Wi-Fi network, not public or guest Wi-Fi. NVS encryption has not been enabled by this integration.

A successful save confirms that NVS accepted the values; it does not prove that the backend is deployed, that Supabase is provisioned, or that a tool call succeeds.

## 6. Verify backend authentication and tools

After the migration, device row and Cloud Run service are ready, test authentication from a trusted computer. Keep the secret in a local shell variable; do not paste it into a shared terminal transcript.

```sh
TOKEN_RESPONSE="$(curl -sS -X POST https://YOUR_CLOUD_RUN_URL/v1/auth/token \
  -H 'Content-Type: application/json' \
  --data-binary "{\"deviceId\":\"$DEVICE_ID\",\"secret\":\"$DEVICE_SECRET\"}")"
printf '%s\n' "$TOKEN_RESPONSE"
```

A successful response contains `ok: true`, an `accessToken`, `tokenType: "Bearer"` and `expiresIn: 900`.

Then test web search:

```sh
curl -i -X POST https://YOUR_CLOUD_RUN_URL/v1/tools/execute \
  -H "Authorization: Bearer YOUR_ACCESS_TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"tool":"web_search","input":{"query":"giá vàng SJC hôm nay"}}'
```

A successful response contains `ok: true`, `tool`, `data` and `fetchedAt`. A missing Gemini key returns a configuration error.

Gold and fuel are expected to return a clear 503 configuration error until their feed URLs are configured. Do not point them at guessed endpoints. Each feed must be an HTTPS JSON endpoint hosted on:

- Gold: `sjc.com.vn` or a subdomain.
- Fuel: `moit.gov.vn`, `congthuong.vn` or a subdomain.

The feed must return one JSON object with `product`, positive numeric `value`, `unit`, ISO timestamp `effectiveAt` and official HTTPS `sourceUrl`. The product name must exactly match the requested product after normalization. Redirects are rejected.

## 7. Verify from Gemini Live on the device

Only after the user has approved and performed the firmware build and flash/OTA:

1. Confirm Web Admin reports Wi-Fi connected and Gemini enabled.
2. Confirm the selected model is `gemini-3.8-live` for the current ECC Function Calling bridge. Other listed models may retain voice operation but do not currently receive these ECC declarations.
3. Start a voice session and ask for a current fact that requires a web search.
4. Check Gemini diagnostics for `tool_call` followed by `tool_response_sent`.
5. Confirm the spoken answer is grounded in the returned search result.
6. Repeat with gold/fuel only after their official feeds are configured.
7. Re-test ordinary voice conversation, microphone, speaker, Wi-Fi, OLED, Web Admin and OTA to ensure the existing firmware behavior remains intact.

## 8. Known limitations to resolve in a later approved code batch

- The ECC worker queue has a bounded depth of two. If it is full, the tool-call event is rejected rather than blocking the WebSocket receive callback.
- Cancellation invalidates queued results and suppresses responses, but cannot interrupt an HTTP request already in progress; each HTTP request has an 8-second timeout.
- Session resumption is used on the next `OpenAudioChannel` call. This patch does not add an independent reconnect supervisor after an unexpected socket drop.
- Device secret is stored in NVS without verified flash/NVS encryption.
- There are no route-level integration tests for auth/JWT/audit and no hardware end-to-end test yet.
- Gold/fuel official JSON feed endpoints have not been identified or configured.
- Session handles are persisted in Supabase. If Gemini rejects an expired handle during setup, firmware clears it and retries once with a fresh session; this fallback has not yet been validated on physical hardware.

Do not treat a healthy `/health` response or successful local unit tests as proof that the full ESP32-to-Gemini-to-ECC flow works.
