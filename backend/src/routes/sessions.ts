import { Router } from "express";
import { z } from "zod";
import { requireDevice } from "../auth/device-auth.js";
import { getSupabase } from "../supabase/client.js";

export const sessionsRouter = Router();
const providerSchema = z.string().trim().min(1).max(40).regex(/^[a-z0-9_-]+$/i);
sessionsRouter.use(requireDevice);

sessionsRouter.get("/v1/sessions/current", async (req, res) => {
  const provider = providerSchema.safeParse(req.query.provider ?? "gemini_live");
  if (!provider.success) { res.status(400).json({ ok: false, error: { code: "invalid_provider", message: "Invalid session provider." } }); return; }
  try {
    const now = new Date().toISOString();
    const { data, error } = await getSupabase().from("conversation_sessions")
      .select("id,provider,session_handle,expires_at,updated_at")
      .eq("device_id", req.deviceId!).eq("provider", provider.data)
      .or(`expires_at.is.null,expires_at.gt.${now}`)
      .order("updated_at", { ascending: false }).limit(1).maybeSingle();
    if (error) throw error;
    res.json({ ok: true, session: data ?? null });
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
    const { data: existing, error: readError } = await getSupabase().from("conversation_sessions")
      .select("id").eq("device_id", req.deviceId!).eq("provider", parsed.data.provider)
      .order("updated_at", { ascending: false }).limit(1).maybeSingle();
    if (readError) throw readError;
    const payload = {
      device_id: req.deviceId!, provider: parsed.data.provider,
      session_handle: parsed.data.sessionHandle, expires_at: parsed.data.expiresAt ?? null,
      updated_at: new Date().toISOString()
    };
    if (existing) {
      const { data, error } = await getSupabase().from("conversation_sessions").update(payload).eq("id", existing.id)
        .select("id,provider,session_handle,expires_at,updated_at").single();
      if (error) throw error;
      res.status(200).json({ ok: true, session: data });
    } else {
      const { data, error } = await getSupabase().from("conversation_sessions").insert(payload)
        .select("id,provider,session_handle,expires_at,updated_at").single();
      if (error) throw error;
      res.status(200).json({ ok: true, session: data });
    }
  } catch {
    res.status(503).json({ ok: false, error: { code: "session_save_failed", message: "Session state could not be saved." } });
  }
});

sessionsRouter.delete("/v1/sessions/current", async (req, res) => {
  const provider = providerSchema.safeParse(req.query.provider ?? "gemini_live");
  if (!provider.success) { res.status(400).json({ ok: false, error: { code: "invalid_provider", message: "Invalid session provider." } }); return; }
  try {
    const { error } = await getSupabase().from("conversation_sessions")
      .delete().eq("device_id", req.deviceId!).eq("provider", provider.data);
    if (error) throw error;
    res.json({ ok: true, cleared: true });
  } catch {
    res.status(503).json({ ok: false, error: { code: "session_clear_failed", message: "Session state could not be cleared." } });
  }
});
