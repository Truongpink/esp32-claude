import { z } from "zod";
export const config = z.object({
  NODE_ENV: z.string().default("development"),
  PORT: z.coerce.number().int().positive().default(8080),
  SUPABASE_URL: z.string().url(),
  SUPABASE_SERVICE_ROLE_KEY: z.string().min(1),
  JWT_SECRET: z.string().min(32, "JWT_SECRET must be at least 32 characters"),
  GEMINI_API_KEY: z.string().optional(),
  GEMINI_SEARCH_MODEL: z.string().default("gemini-2.5-flash"),
  GOLD_PRICE_SOURCE_URL: z.string().url().optional(),
  FUEL_PRICE_SOURCE_URL: z.string().url().optional()
}).parse(process.env);
