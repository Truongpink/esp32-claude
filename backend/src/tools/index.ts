import { z } from "zod";
import { webSearch } from "./web-search.js";
import { getGoldPrice } from "./gold-price.js";
import { getFuelPrice } from "./fuel-price.js";
import { readMemory, saveMemory } from "./memory.js";
export const toolRequestSchema = z.object({
  tool: z.enum(["web_search", "gold_price", "fuel_price", "memory_read", "memory_save"]),
  input: z.record(z.string(), z.unknown()).default({})
});
export type ToolName = z.infer<typeof toolRequestSchema>["tool"];
export async function executeTool(tool: ToolName, input: Record<string, unknown>, deviceId: string) {
  switch (tool) {
    case "web_search": return webSearch(z.string().trim().min(2).max(400).parse(input.query));
    case "gold_price": return getGoldPrice(input.product === undefined ? "SJC" : z.string().trim().min(1).max(80).parse(input.product));
    case "fuel_price": return getFuelPrice(input.product === undefined ? "RON95-III" : z.string().trim().min(1).max(80).parse(input.product));
    case "memory_read": return readMemory(deviceId, input.memory_type === undefined ? undefined : z.string().trim().min(1).max(40).parse(input.memory_type));
    case "memory_save": return saveMemory(deviceId, z.string().trim().min(1).max(2000).parse(input.content),
      input.memory_type === undefined ? "long_term" : z.string().trim().min(1).max(40).parse(input.memory_type));
  }
}
