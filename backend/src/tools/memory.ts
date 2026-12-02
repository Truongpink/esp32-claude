import { createHash } from "node:crypto";
import { z } from "zod";
import { getSupabase } from "../supabase/client.js";

const typeSchema = z.enum(["session", "long_term", "user_preferences", "project_knowledge"]);
const textSchema = z.string().trim().min(1).max(2000);

const sensitiveAssignment = /(?:api[_ -]?key|secret|password|passwd|authorization|bearer|private[_ -]?key|refresh[_ -]?token|access[_ -]?token)\s*[:=]\s*\S+/i;
const jwtLike = /\beyJ[a-zA-Z0-9_-]{10,}\.[a-zA-Z0-9_-]{10,}\.[a-zA-Z0-9_-]{10,}\b/;
const providerKey = /\b(?:AIza[0-9A-Za-z_-]{20,}|sk-[A-Za-z0-9_-]{20,}|AKIA[0-9A-Z]{16})\b/;
const privateKeyBlock = /-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----/i;

export function validateMemoryText(value: unknown): string {
  const text = textSchema.parse(value);
  if (sensitiveAssignment.test(text) || jwtLike.test(text) || providerKey.test(text) || privateKeyBlock.test(text)) {
    throw Object.assign(new Error("Memory must not contain credentials, tokens or secrets."), {
      status: 400, code: "sensitive_memory_rejected"
    });
  }
  return text;
}

export async function readMemory(deviceId: string, type?: string) {
  const parsedType = type === undefined ? undefined : typeSchema.parse(type);
  let query = getSupabase().from("memory_entries").select("id,memory_type,content,importance,updated_at")
    .eq("device_id", deviceId).order("importance", { ascending: false })
    .order("updated_at", { ascending: false }).limit(4);
  if (parsedType) query = query.eq("memory_type", parsedType);
  const { data, error } = await query;
  if (error) throw Object.assign(new Error("Persistent memory is temporarily unavailable."), { status: 503, code: "memory_unavailable" });
  return { entries: data ?? [] };
}

export async function saveMemory(deviceId: string, content: string, type = "long_term", importance = 50) {
  const memoryType = typeSchema.parse(type);
  const text = validateMemoryText(content);
  const contentHash = createHash("sha256").update(text, "utf8").digest("hex");
  const { data, error } = await getSupabase().from("memory_entries").upsert({
    device_id: deviceId, memory_type: memoryType, content: { text }, content_hash: contentHash,
    importance: z.number().int().min(0).max(100).parse(importance),
    updated_at: new Date().toISOString()
  }, { onConflict: "device_id,memory_type,content_hash" })
    .select("id,memory_type,content,importance,created_at,updated_at").single();
  if (error) throw Object.assign(new Error("Persistent memory could not be saved."), { status: 503, code: "memory_write_failed" });
  try {
    const { data: excess } = await getSupabase().from("memory_entries").select("id")
      .eq("device_id", deviceId).order("importance", { ascending: false })
      .order("updated_at", { ascending: false }).range(100, 199);
    const staleIds = (excess ?? []).map(entry => entry.id);
    if (staleIds.length) {
      await getSupabase().from("memory_entries").delete().eq("device_id", deviceId).in("id", staleIds);
    }
  } catch {
    // A successful memory write must not fail because best-effort retention cleanup failed.
  }
  return { saved: true, entry: data };
}
