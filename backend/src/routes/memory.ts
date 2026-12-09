import { Router } from "express";
import { z } from "zod";
import { requireDevice } from "../auth/device-auth.js";
import { getSupabase } from "../supabase/client.js";

export const memoryRouter = Router();
const memoryType = z.enum(["session", "long_term", "user_preferences", "project_knowledge"]);
const memoryInput = z.object({
  type: memoryType,
  text: z.string().trim().min(1).max(8000),
  title: z.string().trim().max(200).optional(),
  memoryKey: z.string().trim().min(1).max(160).optional(),
  source: z.enum(["user", "conversation", "project", "system"]).default("conversation"),
  confidence: z.number().min(0).max(1).default(1),
  importance: z.number().int().min(0).max(100).default(50),
  metadata: z.record(z.string(), z.unknown()).default({})
});
const row = "id,memory_type,content,title,memory_key,source,confidence,importance,metadata,created_at,updated_at";

memoryRouter.use(requireDevice);

memoryRouter.get("/v1/memory", async (req, res) => {
  const type = req.query.type === undefined ? undefined : memoryType.safeParse(req.query.type);
  if (type && !type.success) { res.status(400).json({ ok: false, error: { code: "invalid_memory_type" } }); return; }
  const limit = Math.min(100, Math.max(1, Number.parseInt(String(req.query.limit ?? "50"), 10) || 50));
  const { data, error } = await getSupabase().from("memory_entries").select(row)
    .eq("device_id", req.deviceId).order("importance", { ascending: false })
    .order("updated_at", { ascending: false }).limit(limit)
    .match(type?.success ? { memory_type: type.data } : {});
  if (error) { res.status(503).json({ ok: false, error: { code: "memory_read_failed" } }); return; }
  res.json({ ok: true, items: data ?? [] });
});

memoryRouter.post("/v1/memory", async (req, res) => {
  const parsed = memoryInput.safeParse(req.body);
  if (!parsed.success) { res.status(400).json({ ok: false, error: { code: "invalid_memory", details: parsed.error.flatten() } }); return; }
  const value = parsed.data;
  const payload = {
    device_id: req.deviceId, memory_type: value.type,
    content: { text: value.text }, title: value.title ?? null,
    memory_key: value.memoryKey ?? null, source: value.source,
    confidence: value.confidence, importance: value.importance,
    metadata: value.metadata, updated_at: new Date().toISOString()
  };
  const client = getSupabase();
  let result;
  if (value.memoryKey) {
    const existing = await client.from("memory_entries").select("id")
      .eq("device_id", req.deviceId).eq("memory_key", value.memoryKey).maybeSingle();
    if (existing.error) { res.status(503).json({ ok: false, error: { code: "memory_lookup_failed" } }); return; }
    result = existing.data
      ? await client.from("memory_entries").update(payload).eq("device_id", req.deviceId).eq("id", existing.data.id).select(row).single()
      : await client.from("memory_entries").insert(payload).select(row).single();
  } else {
    result = await client.from("memory_entries").insert(payload).select(row).single();
  }
  if (result.error) { res.status(503).json({ ok: false, error: { code: "memory_write_failed" } }); return; }
  res.status(200).json({ ok: true, item: result.data });
});

memoryRouter.patch("/v1/memory/:id", async (req, res) => {
  const parsed = memoryInput.partial().refine(v => Object.keys(v).length > 0).safeParse(req.body);
  const id = z.string().uuid().safeParse(req.params.id);
  if (!id.success || !parsed.success) { res.status(400).json({ ok: false, error: { code: "invalid_memory_update" } }); return; }
  const v = parsed.data;
  const update: Record<string, unknown> = { updated_at: new Date().toISOString() };
  if (v.type) update.memory_type = v.type;
  if (v.text !== undefined) update.content = { text: v.text };
  if (v.title !== undefined) update.title = v.title;
  if (v.memoryKey !== undefined) update.memory_key = v.memoryKey;
  if (v.source) update.source = v.source;
  if (v.confidence !== undefined) update.confidence = v.confidence;
  if (v.importance !== undefined) update.importance = v.importance;
  if (v.metadata !== undefined) update.metadata = v.metadata;
  const { data, error } = await getSupabase().from("memory_entries").update(update)
    .eq("device_id", req.deviceId).eq("id", id.data).select(row).maybeSingle();
  if (error) { res.status(503).json({ ok: false, error: { code: "memory_update_failed" } }); return; }
  if (!data) { res.status(404).json({ ok: false, error: { code: "memory_not_found" } }); return; }
  res.json({ ok: true, item: data });
});

memoryRouter.delete("/v1/memory/:id", async (req, res) => {
  const id = z.string().uuid().safeParse(req.params.id);
  if (!id.success) { res.status(400).json({ ok: false, error: { code: "invalid_memory_id" } }); return; }
  const { data, error } = await getSupabase().from("memory_entries").delete()
    .eq("device_id", req.deviceId).eq("id", id.data).select("id").maybeSingle();
  if (error) { res.status(503).json({ ok: false, error: { code: "memory_delete_failed" } }); return; }
  if (!data) { res.status(404).json({ ok: false, error: { code: "memory_not_found" } }); return; }
  res.json({ ok: true, deletedId: data.id });
});

memoryRouter.get("/v1/context", async (req, res) => {
  const query = z.string().trim().max(500).safeParse(String(req.query.query ?? ""));
  if (!query.success) { res.status(400).json({ ok: false, error: { code: "invalid_context_query" } }); return; }
  const limit = Math.min(30, Math.max(1, Number.parseInt(String(req.query.limit ?? "12"), 10) || 12));
  const { data, error } = await getSupabase().from("memory_entries")
    .select("id,memory_type,content,title,importance,confidence,updated_at")
    .eq("device_id", req.deviceId).order("importance", { ascending: false })
    .order("updated_at", { ascending: false }).limit(100);
  if (error) { res.status(503).json({ ok: false, error: { code: "context_retrieval_failed" } }); return; }
  const terms = query.data.toLocaleLowerCase().split(/\s+/).filter(t => t.length > 1);
  const ranked = (data ?? []).map(item => {
    const text = String((item.content as { text?: string } | null)?.text ?? "");
    const haystack = `${item.title ?? ""} ${text}`.toLocaleLowerCase();
    const matches = terms.reduce((n, term) => n + (haystack.includes(term) ? 1 : 0), 0);
    return { ...item, relevance: terms.length ? matches / terms.length : 0,
      score: item.importance * 0.6 + item.confidence * 20 + (terms.length ? matches / terms.length * 40 : 0) };
  }).sort((a, b) => b.score - a.score).slice(0, limit);
  const context = ranked.map(item => `[${item.memory_type}] ${item.title ? item.title + ": " : ""}${(item.content as { text?: string }).text ?? ""}`).join("\n");
  res.json({ ok: true, query: query.data, context, items: ranked });
});
