# ECC Shin backend (Google Cloud)

ECC Shin is the server-side companion for ChatAI TPIOS. It uses Google Cloud Run, Firestore and Gemini API. The ESP32 API contract remains unchanged.

## Architecture
- Cloud Run: HTTPS API and backend runtime.
- Firestore: devices, conversation sessions, persistent memory and tool audit logs.
- Gemini API: Google Search grounding for `web_search`.
- Cloud Run Application Default Credentials: backend-to-Firestore authentication. No service-account JSON key is stored in firmware or repository.

## Endpoints
- `GET /health`
- `POST /v1/auth/token`
- `POST /v1/tools/execute`
- `GET/POST/DELETE /v1/memory`
- `GET/PUT/DELETE /v1/sessions/current`

## Local development
Node.js 22+. Authenticate with Google Application Default Credentials (for example, `gcloud auth application-default login`) and select a project with Firestore enabled.

```sh
cd backend
npm install
export GOOGLE_CLOUD_PROJECT="YOUR_PROJECT_ID"
export JWT_SECRET="$(openssl rand -hex 32)"
export GEMINI_API_KEY="YOUR_GEMINI_API_KEY"
npm run typecheck
npm test
npm run build
npm run dev
```

## Provision a device
With ADC authenticated and Firestore access granted:
```sh
npm run provision:device -- chatai-tpios-01
```
The command creates or rotates that device's secret, stores only its SHA-256 hash and prints the plaintext secret once. Keep it private and enter it in the ESP32 Web Admin.

## Deploy
See [DEPLOYMENT.md](./DEPLOYMENT.md). Deployment and cloud resource creation are operator-controlled; this repository change does not deploy anything.

## Security
- Device secrets are stored as SHA-256 digests and compared in constant time.
- JWT lifetime is 15 minutes.
- Firestore access uses Cloud Run's service identity and IAM.
- Never expose Firestore credentials or Gemini API keys to the ESP32.
- Configure only the minimum Firestore permissions needed for the runtime service account.
- The ESP32 Web Admin currently uses HTTP on the local network; enter secrets only on a trusted private Wi-Fi network.
- Gold/fuel feeds remain fail-closed until verified official HTTPS JSON feeds are configured.
