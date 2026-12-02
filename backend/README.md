# ECC Shin backend — phase 1

Cloud Run service foundation for device authentication and server-side tools. This phase does not change ESP32 firmware, Web Admin, OTA, Wi-Fi, or Gemini Live.

## Endpoints
- GET /health: process health only.
- POST /v1/auth/token: exchange a provisioned device credential for a 15-minute HS256 JWT.
- POST /v1/tools/execute: authenticated execution of web_search, gold_price, and fuel_price.

This is the backend contract for a later Gemini Live toolCall/toolResponse bridge. This commit does not connect it to ESP32 audio.

## Environment
Required: PORT (defaults to 8080), SUPABASE_URL, SUPABASE_SERVICE_ROLE_KEY, JWT_SECRET (at least 32 characters).
Optional: GEMINI_API_KEY (required for web search), GEMINI_SEARCH_MODEL (defaults to gemini-2.5-flash), GOLD_PRICE_SOURCE_URL, FUEL_PRICE_SOURCE_URL.

Keep service-role credentials, JWT secret, Gemini key, and device secrets in Secret Manager or a local ignored environment file. Never place them in firmware source, Web Admin, logs, or this repository.

## Device provisioning
Apply supabase/migrations/202612020001_ecc_shin_core.sql in Supabase SQL editor. Generate a unique high-entropy secret per device and store only its SHA-256 hex digest in devices.credential_hash:

```sh
node -e "console.log(require('node:crypto').createHash('sha256').update(process.argv[1]).digest('hex'))" 'YOUR_RANDOM_DEVICE_SECRET'
```

Insert device_id and the resulting digest into public.devices. Do not share plaintext secrets in chat or commit them. The device posts its ID and secret over HTTPS to /v1/auth/token; subsequent tool calls use the returned bearer token.

## Tool request
```json
{ "tool": "web_search", "input": { "query": "..." } }
```
Or use gold_price / fuel_price with optional product. Success returns { ok, requestId, tool, data, fetchedAt }.

## Data source safety
Web search uses Gemini Google Search grounding and returns source URLs from grounding metadata. Gold and fuel adapters intentionally fail closed until approved official JSON feeds are configured. Gold must use HTTPS on sjc.com.vn; fuel must use HTTPS on moit.gov.vn or congthuong.vn. Each feed returns JSON with product, positive numeric value, unit, ISO effectiveAt, and official sourceUrl. Backend validates the contract and marks old observations stale; it never fabricates prices or scrapes arbitrary hosts.

## Local checks
```sh
cd backend
npm install
export SUPABASE_URL="https://YOUR_PROJECT.supabase.co"
export SUPABASE_SERVICE_ROLE_KEY="local-only"
export JWT_SECRET="replace-with-at-least-32-random-characters"
npm run typecheck
npm test
npm run dev
```

## Manual Cloud Run deployment (not performed)
Build/deploy this directory with its Dockerfile only after cloud resources and costs are approved. Supply secrets from Secret Manager. Configure vetted official price feed URLs only after verifying provider ownership and response contract. No Cloud resources are created by this commit.

## Phase boundary
Backend foundation and initial database schema only. Memory CRUD, session resumption, Gemini Live tool-call integration, music, Cloud deployment, firmware build, Actions, flash, and OTA remain out of scope.
