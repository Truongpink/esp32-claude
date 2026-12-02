import { Router } from "express";
import { z } from "zod";
import { requireDevice } from "../auth/device-auth.js";
import { getSupabase } from "../supabase/client.js";

export const memoryRouter = Router();
const memoryType = z.enum(["session", "long_term", "user_preferences", "project_knowledge"]);
const contentSchema = z.unknown().refine((value) => {
  try { return Buffer.byteLength(JSON.stringify(value), "utf8") <= 2048; } catch { return false; }
}, "Memory content must be JSON serializable and at most 2 KiB.");

memoryRouter.use(requireDevice);
memoryRouter.get("/v1/memory", async (req, res) => {
  const type = req.query.type === undefined ? undefined : memoryType.safeParse(req.query.type);
  const limit = z.coerce.number().int().min(1).max(4).catch(4).parse(req.query.limit);
  if (type && !type.success) {
    res.status(400).json({ ok: false, error: { code: "invalid_memory_type", message: "Unsupported memory type." } });
    return;
  }
  try {
    let query = getSupabase().from("memory_entries").select("id,memory_type,content,importance,created_at,updated_at")
      .eq("device_id", req.deviceId!).order("importance", { ascending: false }).order("updated_at", { ascending: false }).limit(limit);
    if (type?.success) query = query.eq("memory_type", type.data);
    const { data, error } = await query;
    if (error) throw error;
    res.json({ ok: true, entries: data ?? [] });
  } catch {
    res.status(503).json({ ok: false, error: { code: "memory_unavailable", message: "Persistent memory is temporarily unavailable." } });
  }
});
memoryRouter.post("/v1/memory", async (req, res) => {
  const parsed = z.object({
    type: memoryType.default("long_term"),
    content: contentSchema,
    importance: z.number().int().min(0).max(100).default(50)
  }).safeParse(req.body);
  if (!parsed.success) {
    res.status(400).json({ ok: false, error: { code: "invalid_memory", message: "Provide a valid memory type, content and importance." } });
    return;
  }
  try {
    const { data, error } = await getSupabase().from("memory_entries").insert({
      device_id: req.deviceId!, memory_type: parsed.data.type,
      content: parsed.data.content, importance: parsed.data.importance
    }).select("id,memory_type,content,importance,created_at,updated_at").single();
    if (error) throw error;
    res.status(201).json({ ok: true, entry: data });
  } catch {
    res.status(503).json({ ok: false, error: { code: "memory_write_failed", message: "Persistent memory could not be saved." } });
  }
});
memoryRouter.delete("/v1/memory/:id", async (req, res) => {
  const id = z.string().uuid().safeParse(req.params.id);
  if (!id.success) {
    res.status(400).json({ ok: false, error: { code: "invalid_memory_id", message: "A valid memory ID is required." } });
    return;
  }
  try {
    const { data, error } = await getSupabase().from("memory_entries").delete()
      .eq("id", id.data).eq("device_id", req.deviceId!).select("id").maybeSingle();
    if (error) throw error;
    if (!data) { res.status(404).json({ ok: false, error: { code: "memory_not_found", message: "Memory entry was not found." } }); return; }
    res.json({ ok: true, deleted: true });
  } catch {
    res.status(503).json({ ok: false, error: { code: "memory_delete_failed", message: "Persistent memory could not be deleted." } });
  }
});
