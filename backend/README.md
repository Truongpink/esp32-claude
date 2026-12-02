# ECC Shin backend

ECC Shin is the server-side companion for ChatAI TPIOS. The current integration connects Gemini Live Function Calling on the ESP32-S3 to five authenticated backend tools:

- `web_search` — Google Search grounding through the Gemini API.
- `gold_price` — validated official JSON feed adapter (not active until a feed is configured).
- `fuel_price` — validated official JSON feed adapter (not active until a feed is configured).
- `memory_read` / `memory_save` — per-device persistent memory through Supabase.

## Current implementation status

- Backend API, device-secret authentication, short-lived JWTs, tool execution and audit logging: implemented.
- Supabase schema for devices, sessions, memory entries and tool audit: migrations authored, not applied automatically.
- ESP32 ECC client and Gemini Live tool declarations/response bridge: committed. Tool HTTP work runs on a bounded FreeRTOS worker queue, outside the WebSocket receive callback.
- Cloud Run deployment, Supabase migration, device provisioning and firmware build/flash: operator steps; none are performed by this repository workflow.
- Device-scoped memory read/write/delete APIs and Gemini memory tools: implemented in source; memory writes reject common credential patterns and upsert by a SHA-256 content fingerprint, and retain at most 100 ranked entries per device. Requires migrations `202612020002` and `202612020003`.
- Session-handle read/save/clear APIs: implemented. Gemini Live firmware now requests resumable handles, queues updates for background persistence, and loads the latest handle on the next channel open.

## Endpoints

- `GET /health` — process health only; it does not verify Supabase connectivity.
- `POST /v1/auth/token` — exchanges a provisioned device ID and secret for a 15-minute JWT.
- `POST /v1/tools/execute` — executes search, price and memory tools with a device bearer token.
- `GET/POST/DELETE /v1/memory` — read, save and delete device-scoped memory.
- `GET/PUT/DELETE /v1/sessions/current` — read, save and clear a provider session handle.

## Local development

Requirements: Node.js 22 or newer.

```sh
cd backend
npm install
export SUPABASE_URL="https://YOUR_PROJECT.supabase.co"
export SUPABASE_SERVICE_ROLE_KEY="local-only-service-role-key"
export JWT_SECRET="replace-with-at-least-32-random-characters"
npm run typecheck
npm test
npm run build
npm run dev
```

The tests use mocked price-feed responses and validate memory-content safety; they do not require a live Supabase project. The server itself requires the environment variables above at startup.

## Deployment and device setup

See [DEPLOYMENT.md](./DEPLOYMENT.md) for the ordered Supabase, Cloud Run, device provisioning, Web Admin configuration and verification procedure.

**Important:** do not deploy Cloud Run, enable paid cloud services, apply the migration to production, or build/flash firmware without the device owner's separate approval.

## Security notes

- Store service-role credentials, JWT signing secret, Gemini API key and device secrets in Secret Manager or a secure local environment. Never commit them.
- The backend stores only a SHA-256 digest of each device secret in `devices.credential_hash`.
- The ESP32 stores its device secret in NVS. NVS encryption is not enabled by this integration.
- The local Web Admin exposes ECC credential fields. Its LAN HTTP connection is unencrypted; configure credentials only on a trusted private Wi-Fi network.
- Gemini session handles are short-lived credentials (documented validity: 2 hours after session termination); they are stored in the private Supabase table and are never written to diagnostic logs.
- The gold and fuel adapters reject unapproved hosts, redirects, oversized/non-JSON responses, mismatched products and invalid values. They fail closed when no feed URL is configured.
