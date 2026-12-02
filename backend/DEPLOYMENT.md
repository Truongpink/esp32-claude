# ECC Shin — Google Cloud deployment

This is an operator-run guide. The repository changes do not create cloud resources, enable billing, deploy Cloud Run, or provision a device.

## 1. Google Cloud project
1. Create or select one Google Cloud project.
2. Attach billing only after reviewing the current pricing and budget.
3. Enable Cloud Run, Cloud Build, Artifact Registry and Firestore APIs only when ready to deploy.
4. Create a Firestore database in Native mode, choosing a region close to the Cloud Run region. Prefer the same region for lower latency and no cross-region database traffic.
5. Create a dedicated Cloud Run runtime service account. Grant it only Firestore data access required by ECC Shin (for example, Cloud Datastore User). Do not download a service-account JSON key.

## 2. Configure secrets
Create Secret Manager secrets for:
- `JWT_SECRET`: at least 32 random characters.
- `GEMINI_API_KEY`: Google AI Studio API key used by the backend web-search tool.

Do not put secret values in GitHub, source files, ESP32 firmware or screenshots.

## 3. Deploy Cloud Run
Deploy the `backend/` directory using the included Dockerfile and Node.js 22 runtime. Configure:
- Service: `ecc-shin`
- Region: same region as Firestore where practical (for example `asia-southeast1`)
- `NODE_ENV=production`
- `GOOGLE_CLOUD_PROJECT=YOUR_PROJECT_ID`
- `JWT_SECRET`: Secret Manager reference
- `GEMINI_API_KEY`: Secret Manager reference
- `GEMINI_SEARCH_MODEL=gemini-2.5-flash` (optional; this is the default)
- `GOLD_PRICE_SOURCE_URL` and `FUEL_PRICE_SOURCE_URL`: leave unset until an approved official feed is verified
- Runtime service account: the dedicated account from step 1

The service must be reachable over HTTPS because the ESP32 cannot present Google IAM credentials. Configure Cloud Run to allow unauthenticated invocation at the service layer (grant `roles/run.invoker` to `allUsers`) only because the application itself enforces device-secret/JWT authentication on protected routes. Keep all data routes behind `requireDevice`; only health and the rate-limited device-token exchange are public. Never expose Firestore or its Admin SDK directly to the internet.

After deployment, record the HTTPS URL and check `GET /health`. This checks process health only, not Firestore or Gemini connectivity.

## 4. Provision the ESP32 device
Run from `backend/` in a trusted environment authenticated with Google ADC and using a principal allowed to write Firestore:
```sh
npm install
export GOOGLE_CLOUD_PROJECT="YOUR_PROJECT_ID"
export JWT_SECRET="$(openssl rand -hex 32)"
npm run provision:device -- chatai-tpios-01
```
The command creates a new 32-byte random secret, stores its SHA-256 hash in `devices/{deviceId}`, and prints the plaintext secret once. **Save it privately immediately.** Running the command again for the same ID rotates the secret and invalidates the old one.

## 5. Configure Web Admin
On the trusted private Wi-Fi network, open the ESP32 Web Admin and enter:
- Backend URL: the Cloud Run HTTPS URL
- Device ID: the exact ID provisioned above
- Device Secret: the one-time secret printed by the provisioning command

Save. The ESP32 does not expose the secret for reading back. Keep Gemini API Key in its existing Gemini configuration; it is not the Device Secret.

## 6. Verify
1. `GET /health` returns process health.
2. Authenticate with `POST /v1/auth/token`; expect a 15-minute bearer token.
3. Use the bearer token for `POST /v1/tools/execute`.
4. Test memory save/read/delete and session save/read/clear.
5. Test Gemini Live Function Calling on the device after the owner separately authorizes firmware build and OTA.

## Data layout
- `devices/{deviceId}`: `credential_hash`, `is_active`, timestamps.
- `conversation_sessions/{sha256(deviceId:provider)}`: device, provider, session handle, expiry and update time.
- `memory_entries/{sha256(deviceId + type + contentHash)}`: device, type, content, importance, content hash and timestamps.
- `tool_audit_logs/{autoId}`: device, tool, status, request ID and timestamp.

Firestore security rules do not protect server-side Admin SDK access; IAM on the Cloud Run service identity is the primary control. Do not grant broad project Editor permissions to the runtime identity.
