import express from "express";
import helmet from "helmet";
import { rateLimit } from "express-rate-limit";
import { z } from "zod";
import { config } from "./config.js";
import { db } from "./firestore/client.js";
import { issueDeviceToken, hashMatchesSecret } from "./auth/device-auth.js";
import { healthRouter } from "./routes/health.js";
import { toolsRouter } from "./routes/tools.js";
import { memoryRouter } from "./routes/memory.js";
import { sessionsRouter } from "./routes/sessions.js";
const app = express();
app.disable("x-powered-by");
app.set("trust proxy", 1);
app.use(helmet());
app.use(express.json({ limit: "16kb", strict: true }));
app.use(rateLimit({ windowMs: 60_000, limit: 60, standardHeaders: "draft-8", legacyHeaders: false }));
app.use(healthRouter);
app.post("/v1/auth/token", rateLimit({ windowMs: 60_000, limit: 8, standardHeaders: "draft-8", legacyHeaders: false }), async (req, res) => {
  const parsed = z.object({
    deviceId: z.string().trim().regex(/^[A-Za-z0-9._:-]{1,128}$/),
    secret: z.string().min(32).max(256)
  }).safeParse(req.body);
  if (!parsed.success) { res.status(400).json({ ok: false, error: { code: "invalid_request", message: "A valid device ID and provisioned device secret are required." } }); return; }
  try {
    const snapshot = await db().collection("devices").doc(parsed.data.deviceId).get();
    const data = snapshot.data();
    if (!data || data.is_active !== true || typeof data.credential_hash !== "string" ||
        !hashMatchesSecret(data.credential_hash, parsed.data.secret)) {
      res.status(401).json({ ok: false, error: { code: "device_auth_failed", message: "Device authentication failed." } }); return;
    }
    const accessToken = await issueDeviceToken(parsed.data.deviceId);
    res.status(200).json({ ok: true, accessToken, tokenType: "Bearer", expiresIn: 900 });
  } catch {
    res.status(503).json({ ok: false, error: { code: "auth_service_unavailable", message: "Device authentication is temporarily unavailable." } });
  }
});
app.use(toolsRouter);
app.use(memoryRouter);
app.use(sessionsRouter);
app.use((_req, res) => res.status(404).json({ ok: false, error: { code: "not_found", message: "Route not found." } }));
app.use((error: unknown, _req: express.Request, res: express.Response, _next: express.NextFunction) => {
  const malformed = error instanceof SyntaxError;
  res.status(malformed ? 400 : 500).json({ ok: false, error: { code: malformed ? "invalid_json" : "request_error", message: malformed ? "Malformed JSON request." : "Unexpected server error." } });
});
app.listen(config.PORT, "0.0.0.0", () => console.info(`ECC Shin backend listening on port ${config.PORT}`));
