import { Router } from "express";
import { z } from "zod";
import { requireDevice } from "../auth/device-auth.js";
import { getSupabase } from "../supabase/client.js";

export const sessionsRouter = Router();
sessionsRouter.use(requireDevice);

sessionsRouter.put("/v1/sessions/resumption", async (req, res) => {
  const parsed = z.object({
    provider: z.literal("gemini_live").default("gemini_live"),
    handle: z.string().trim().min(1).max(8192),
    expiresAt: z.string().datetime().optional()
  }).safeParse(req.body);
  if (!parsed.success) { res.status(400).json({ ok: false, error: { code: "invalid_session_handle" } }); return; }
  const { data, error } = await getSupabase().from("conversation_sessions").insert({
    device_id: req.deviceId, provider: parsed.data.provider,
    session_handle: parsed.data.handle,
    expires_at: parsed.data.expiresAt ?? null,
    updated_at: new Date().toISOString()
  }).select("id,provider,session_handle,expires_at,updated_at").single();
  if (error) { res.status(503).json({ ok: false, error: { code: "session_save_failed" } }); return; }
  res.json({ ok: true, session: data });
});

sessionsRouter.get("/v1/sessions/resumption", async (req, res) => {
  const { data, error } = await getSupabase().from("conversation_sessions")
    .select("id,provider,session_handle,expires_at,updated_at")
    .eq("device_id", req.deviceId).eq("provider", "gemini_live")
    .order("updated_at", { ascending: false }).limit(1).maybeSingle();
  if (error) { res.status(503).json({ ok: false, error: { code: "session_restore_failed" } }); return; }
  if (!data || (data.expires_at && Date.parse(data.expires_at) <= Date.now())) {
    res.json({ ok: true, session: null }); return;
  }
  res.json({ ok: true, session: data });
});

sessionsRouter.delete("/v1/sessions/resumption", async (req, res) => {
  const { error } = await getSupabase().from("conversation_sessions")
    .delete().eq("device_id", req.deviceId).eq("provider", "gemini_live");
  if (error) { res.status(503).json({ ok: false, error: { code: "session_clear_failed" } }); return; }
  res.json({ ok: true });
});
