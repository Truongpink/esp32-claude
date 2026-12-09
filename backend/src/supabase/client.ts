import { createClient, type SupabaseClient } from "@supabase/supabase-js";
import { config } from "../config.js";
let client: SupabaseClient | undefined;
export function getSupabase(): SupabaseClient {
  client ??= createClient(config.SUPABASE_URL, config.SUPABASE_SERVICE_ROLE_KEY, {
    auth: { autoRefreshToken: false, persistSession: false, detectSessionInUrl: false }
  });
  return client;
}
