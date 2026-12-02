import { z } from "zod";
import { getSupabase } from "../supabase/client.js";

const typeSchema = z.enum(["session", "long_term", "user_preferences", "project_knowledge"]);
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
export async function saveMemory(deviceId: string, content: string, type = "long_term") {
  const memoryType = typeSchema.parse(type);
  const text = z.string().trim().min(1).max(2000).parse(content);
  const { data, error } = await getSupabase().from("memory_entries").insert({
    device_id: deviceId, memory_type: memoryType, content: { text }, importance: 50
  }).select("id,memory_type,content,importance,created_at").single();
  if (error) throw Object.assign(new Error("Persistent memory could not be saved."), { status: 503, code: "memory_write_failed" });
  return { saved: true, entry: data };
}
