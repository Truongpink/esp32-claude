import { Router } from "express";
import { z } from "zod";
import { requireDevice } from "../auth/device-auth.js";
import { db } from "../firestore/client.js";
import { listMemoryEntries, readMemory, saveMemory } from "../tools/memory.js";

export const memoryRouter = Router();
const memoryType = z.enum(["session", "long_term", "user_preferences", "project_knowledge"]);
memoryRouter.use(requireDevice);

memoryRouter.get("/v1/memory", async (req, res) => {
  const type = req.query.type === undefined ? undefined : memoryType.safeParse(req.query.type);
  const limit = z.coerce.number().int().min(1).max(10).catch(10).parse(req.query.limit);
  const offset = z.coerce.number().int().min(0).max(100).catch(0).parse(req.query.offset);
  const query = z.string().trim().max(120).catch("").parse(req.query.q);
  if (type && !type.success) {
    res.status(400).json({ ok: false, error: { code: "invalid_memory_type", message: "Unsupported memory type." } });
    return;
  }
  try {
    const result = await listMemoryEntries(req.deviceId!, type?.success ? type.data : undefined, query, limit, offset);
    res.json({ ok: true, total: result.total, matched: result.matched, entries: result.entries });
  } catch {
    res.status(503).json({ ok: false, error: { code: "memory_unavailable", message: "Persistent memory is temporarily unavailable." } });
  }
});

memoryRouter.post("/v1/memory", async (req, res) => {
  const parsed = z.object({
    type: memoryType.default("long_term"),
    content: z.string().trim().min(1).max(2000),
    importance: z.number().int().min(0).max(100).default(50)
  }).safeParse(req.body);
  if (!parsed.success) {
    res.status(400).json({ ok: false, error: { code: "invalid_memory", message: "Provide a plain-text memory, valid type and importance." } });
    return;
  }
  try {
    const result = await saveMemory(req.deviceId!, parsed.data.content, parsed.data.type, parsed.data.importance);
    res.status(200).json({ ok: true, entry: result.entry, upserted: true });
  } catch (error) {
    const err = error as Error & { status?: number; code?: string };
    if (err.status === 400 && err.code === "sensitive_memory_rejected") {
      res.status(400).json({ ok: false, error: { code: err.code, message: err.message } });
      return;
    }
    res.status(503).json({ ok: false, error: { code: "memory_write_failed", message: "Persistent memory could not be saved." } });
  }
});

memoryRouter.delete("/v1/memory/:id", async (req, res) => {
  const id = z.string().min(1).max(150).safeParse(req.params.id);
  if (!id.success) {
    res.status(400).json({ ok: false, error: { code: "invalid_memory_id", message: "A valid memory ID is required." } });
    return;
  }
  try {
    const ref = db().collection("memory_entries").doc(id.data);
    const snapshot = await ref.get();
    if (!snapshot.exists || snapshot.data()?.device_id !== req.deviceId) {
      res.status(404).json({ ok: false, error: { code: "memory_not_found", message: "Memory entry was not found." } }); return;
    }
    await ref.delete();
    res.json({ ok: true, deleted: true });
  } catch {
    res.status(503).json({ ok: false, error: { code: "memory_delete_failed", message: "Persistent memory could not be deleted." } });
  }
});
