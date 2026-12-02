import { Router } from "express";
import { createHash } from "node:crypto";
import { z } from "zod";
import { requireDevice } from "../auth/device-auth.js";
import { db } from "../firestore/client.js";

export const sessionsRouter = Router();
const providerSchema = z.string().trim().min(1).max(40).regex(/^[a-z0-9_-]+$/i);
function sessionDocumentId(deviceId: string, provider: string) {
  return createHash("sha256").update(`${deviceId}: ${provider}`).digest("hex");
}
sessionsRouter.use(requireDevice);

sessionsRouter.get("/v1/sessions/current", async (req, res) => {
  const provider = providerSchema.safeParse(req.query.provider ?? "gemini_live");
  if (!provider.success) { res.status(400).json({ ok: false, error: { code: "invalid_provider", message: "Invalid session provider." } }); return; }
  try {
    const snapshot = await db().collection("conversation_sessions").doc(sessionDocumentId(req.deviceId!, provider.data)).get();
    const data = snapshot.data();
    if (!data || (data.expires_at && Date.parse(data.expires_at) <= Date.now())) {
      res.json({ ok: true, session: null });
      return;
    }
    res.json({ ok: true, session: {
      id: snapshot.id, provider: data.provider, session_handle: data.session_handle,
      expires_at: data.expires_at ?? null, updated_at: data.updated_at
    } });
  } catch {
    res.status(503).json({ ok: false, error: { code: "session_unavailable", message: "Session state is temporarily unavailable." } });
  }
});

sessionsRouter.put("/v1/sessions/current", async (req, res) => {
  const parsed = z.object({
    provider: providerSchema.default("gemini_live"),
    sessionHandle: z.string().min(1).max(4096),
    expiresAt: z.string().datetime({ offset: true }).optional()
  }).safeParse(req.body);
  if (!parsed.success) { res.status(400).json({ ok: false, error: { code: "invalid_session", message: "Provide a valid provider, session handle and optional expiry." } }); return; }
  try {
    const id = sessionDocumentId(req.deviceId!, parsed.data.provider);
    const now = new Date().toISOString();
    const payload = {
      device_id: req.deviceId!, provider: parsed.data.provider,
      session_handle: parsed.data.sessionHandle,
      expires_at: parsed.data.expiresAt ?? new Date(Date.now() + 2 * 60 * 60 * 1000 + 10 * 60 * 1000).toISOString(),
      updated_at: now
    };
    await db().collection("conversation_sessions").doc(id).set(payload);
    res.status(200).json({ ok: true, session: { id, provider: payload.provider, session_handle: payload.session_handle, expires_at: payload.expires_at, updated_at: payload.updated_at } });
  } catch (error) {
    const firestoreCode = typeof error === "object" && error !== null && "code" in error
      ? String((error as { code?: unknown }).code ?? "unknown")
      : "unknown";
    console.error("[sessions] Firestore save failed", { code: firestoreCode });
    res.status(503).json({ ok: false, error: { code: "session_save_failed", message: "Session state could not be saved." } });
  }
});

sessionsRouter.delete("/v1/sessions/current", async (req, res) => {
  const provider = providerSchema.safeParse(req.query.provider ?? "gemini_live");
  if (!provider.success) { res.status(400).json({ ok: false, error: { code: "invalid_provider", message: "Invalid session provider." } }); return; }
  try {
    await db().collection("conversation_sessions").doc(sessionDocumentId(req.deviceId!, provider.data)).delete();
    res.json({ ok: true, cleared: true });
  } catch {
    res.status(503).json({ ok: false, error: { code: "session_clear_failed", message: "Session state could not be cleared." } });
  }
});
