import { createHash } from "node:crypto";
import { z } from "zod";
import { db } from "../firestore/client.js";

const typeSchema = z.enum(["session", "long_term", "user_preferences", "project_knowledge"]);
const textSchema = z.string().trim().min(1).max(2000);
const sensitiveAssignment = /(?:api[_ -]?key|secret|password|passwd|authorization|bearer|private[_ -]?key|refresh[_ -]?token|access[_ -]?token)\s*[:=]\s*\S+/i;
const jwtLike = /\beyJ[a-zA-Z0-9_-]{10,}\.[a-zA-Z0-9_-]{10,}\.[a-zA-Z0-9_-]{10,}\b/;
const providerKey = /\b(?:AIza[0-9A-Za-z_-]{20,}|sk-[A-Za-z0-9_-]{20,}|AKIA[0-9A-Z]{16})\b/;
const privateKeyBlock = /-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----/i;

export function validateMemoryText(value: unknown): string {
  const text = textSchema.parse(value);
  if (sensitiveAssignment.test(text) || jwtLike.test(text) || providerKey.test(text) || privateKeyBlock.test(text)) {
    throw Object.assign(new Error("Memory must not contain credentials, tokens or secrets."), { status: 400, code: "sensitive_memory_rejected" });
  }
  return text;
}

export async function readMemory(deviceId: string, type?: string) {
  const parsedType = type === undefined ? undefined : typeSchema.parse(type);
  const snapshot = await db().collection("memory_entries").where("device_id", "==", deviceId).get();
  const entries = snapshot.docs.map(doc => ({ id: doc.id, ...doc.data() }))
    .filter(entry => !parsedType || entry.memory_type === parsedType)
    .sort((a, b) => Number(b.importance ?? 0) - Number(a.importance ?? 0) ||
      String(b.updated_at ?? "").localeCompare(String(a.updated_at ?? "")))
    .slice(0, 4);
  return { entries };
}

export async function listMemoryEntries(deviceId: string, type?: string, query?: string, limit = 10, offset = 0) {
  const parsedType = type === undefined ? undefined : typeSchema.parse(type);
  const normalizedQuery = query?.trim().toLocaleLowerCase("vi-VN") ?? "";
  const snapshot = await db().collection("memory_entries").where("device_id", "==", deviceId).get();
  const all = snapshot.docs.map(doc => {
    const data = doc.data();
    return {
      id: doc.id,
      memory_type: data.memory_type,
      content: data.content,
      importance: data.importance,
      created_at: data.created_at,
      updated_at: data.updated_at
    };
  });
  const filtered = all
    .filter(entry => !parsedType || entry.memory_type === parsedType)
    .filter(entry => !normalizedQuery || String((entry.content as { text?: unknown } | undefined)?.text ?? "")
      .toLocaleLowerCase("vi-VN").includes(normalizedQuery))
    .sort((a, b) => Number(b.importance ?? 0) - Number(a.importance ?? 0) ||
      String(b.updated_at ?? "").localeCompare(String(a.updated_at ?? "")));
  return { total: all.length, matched: filtered.length, entries: filtered.slice(Math.max(0, Math.min(100, offset)), Math.max(0, Math.min(100, offset)) + Math.max(1, Math.min(10, limit))) };
}

export async function saveMemory(deviceId: string, content: string, type = "long_term", importance = 50) {
  const memoryType = typeSchema.parse(type);
  const text = validateMemoryText(content);
  const contentHash = createHash("sha256").update(text, "utf8").digest("hex");
  const id = createHash("sha256").update(`${deviceId}\0${memoryType}\0${contentHash}`).digest("hex");
  const ref = db().collection("memory_entries").doc(id);
  const now = new Date().toISOString();
  const existing = await ref.get();
  const entry = {
    device_id: deviceId, memory_type: memoryType, content: { text }, content_hash: contentHash,
    importance: z.number().int().min(0).max(100).parse(importance),
    created_at: existing.data()?.created_at ?? now, updated_at: now
  };
  await ref.set(entry);
  try {
    const all = await db().collection("memory_entries").where("device_id", "==", deviceId).get();
    const ranked = all.docs.sort((a, b) => Number(b.data().importance ?? 0) - Number(a.data().importance ?? 0) ||
      String(b.data().updated_at ?? "").localeCompare(String(a.data().updated_at ?? "")));
    const batch = db().batch();
    for (const stale of ranked.slice(100)) batch.delete(stale.ref);
    if (ranked.length > 100) await batch.commit();
  } catch {
    // A successful memory write must not fail because best-effort retention cleanup failed.
  }
  return { saved: true, entry: { id, memory_type: entry.memory_type, content: entry.content, importance: entry.importance, created_at: entry.created_at, updated_at: entry.updated_at } };
}
