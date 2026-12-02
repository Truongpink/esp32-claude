process.env.SUPABASE_URL = "https://example.supabase.co";
process.env.SUPABASE_SERVICE_ROLE_KEY = "test-service-role-key";
process.env.JWT_SECRET = "test-jwt-secret-that-is-at-least-32-characters-long";
const { describe, expect, it } = await import("vitest");
const { toolRequestSchema } = await import("../src/tools/index.js");
describe("tool request contract", () => {
  it("accepts all supported tool names", () => {
    for (const tool of ["web_search", "gold_price", "fuel_price", "memory_read", "memory_save"])
      expect(toolRequestSchema.safeParse({ tool, input: {} }).success).toBe(true);
  });
  it("rejects unknown tools and non-object input", () => {
    expect(toolRequestSchema.safeParse({ tool: "arbitrary_sql", input: {} }).success).toBe(false);
    expect(toolRequestSchema.safeParse({ tool: "web_search", input: "query" }).success).toBe(false);
  });
});
