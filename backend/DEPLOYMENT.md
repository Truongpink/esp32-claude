# ECC Shin — deployment and verification guide

This guide describes the operator-controlled steps needed to activate the existing ECC Shin integration. It does not deploy services, modify Supabase, build firmware or flash the ESP32.

## 0. What is and is not ready

Already in the repository:

- Backend routes: `/health`, `/v1/auth/token`, `/v1/tools/execute`.
- Device authentication: SHA-256 digest comparison and 15-minute HS256 JWT.
- Tool adapters: `web_search`, `gold_price`, `fuel_price`.
- Supabase migration: `supabase/migrations/202612020001_ecc_shin_core.sql`.
- Firmware bridge: ECC credentials in NVS, JWT refresh, HTTPS tool requests and Gemini Live function responses.

Still required before a real device call can succeed:

1. A Supabase project with both migrations applied.
2. A Cloud Run service with required secrets/environment configured.
3. A device row provisioned in `public.devices`.
4. ECC backend URL, device ID and device secret saved to the ESP32.\n5. For Gemini memory tools, migration `202612020002_ecc_shin_memory_sessions.sql` must be applied.\n6. Session-handle APIs are available, but automatic Gemini Live session capture/resume is not yet wired into firmware.
5. A firmware build containing the current `main` commit, then a user-performed flash/OTA.
6. A valid official JSON feed URL for gold/fuel if those two tools are to return prices.

The first migration creates session and memory tables. The second migration enables memory-tool audit records and the associated index. Memory CRUD and session-handle APIs are implemented; automatic session-handle exchange with Gemini Live remains a firmware integration task.

## 1. Local checks (no cloud required)

Use Node.js 22+:

```sh
cd backend
npm install
npm run typecheck
npm test
npm run build
```

These commands have not been run as part of this repository review. The existing tests cover credential hashing, tool request validation and price-feed validation with mocked HTTP responses. They do not yet provide full route-level or hardware end-to-end coverage.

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
4. Confirm that these tables exist: `devices`, `conversation_sessions`, `memory_entries`, `tool_audit_logs`.
5. Confirm RLS is enabled. The migration revokes table access from `anon` and `authenticated`, and grants it to `service_role`.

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

The current firmware has no visible ECC credential fields in the Web Admin page. Configuration is supported through its same-origin API.

1. Connect the phone/computer to the same trusted private Wi-Fi as the ESP32.
2. Open `http://chatai.local/api/config` (or the device's current LAN IP plus `/api/config`).
3. Note the returned `model`, `system_prompt` and `enabled` values. The API does not return the Gemini API key or ECC device secret.
4. POST those three existing values unchanged together with the backend URL, device ID and plaintext device secret:

```json
{
  "model": "gemini-3.8-live",
  "system_prompt": "KEEP_THE_EXISTING_SYSTEM_PROMPT_UNCHANGED",
  "enabled": true,
  "ecc_backend_url": "https://YOUR_CLOUD_RUN_URL",
  "ecc_device_id": "chatai-tpios-01",
  "ecc_device_secret": "YOUR_PRIVATE_DEVICE_SECRET"
}
```

Example request:

```sh
curl -X POST http://chatai.local/api/config \
  -H 'Content-Type: application/json' \
  --data-binary @ecc-config.json
```

Do not add an `api_key` field; omitting it preserves the existing Gemini key. Do not replace the existing prompt with the placeholder above. Use the exact prompt returned by GET. The server requires `model`, `system_prompt` and `enabled` in every POST to this endpoint.

The ESP32 Web Admin uses plain HTTP on the LAN. The device secret is therefore exposed to other parties able to observe that local network traffic. Perform this step only on a trusted private Wi-Fi network, not public or guest Wi-Fi. NVS encryption has not been enabled by this integration.

A successful POST should return `ecc_configured: true`. A subsequent GET should show the backend URL, device ID and `ecc_secret_configured: true`, but never the secret itself.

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

- Tool execution is synchronous inside the Gemini WebSocket message handler. A backend request can block for up to 25 seconds; this can increase response latency and delays handling of a cancellation event while the call is running.
- Tool-call cancellation is currently logged but does not abort an in-progress HTTP request.
- Device secret is stored in NVS without verified flash/NVS encryption.
- ECC configuration is API-only; there are no visible fields in the Web Admin HTML.
- There are no route-level integration tests for auth/JWT/audit and no hardware end-to-end test yet.
- Gold/fuel official JSON feed endpoints have not been identified or configured.
- Supabase session/memory tables exist, but persistence and memory APIs are not implemented.

Do not treat a healthy `/health` response or successful local unit tests as proof that the full ESP32-to-Gemini-to-ECC flow works.
