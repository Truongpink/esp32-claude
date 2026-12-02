process.env.SUPABASE_URL = "https://example.supabase.co";
process.env.SUPABASE_SERVICE_ROLE_KEY = "test-service-role-key";
process.env.JWT_SECRET = "test-jwt-secret-that-is-at-least-32-characters-long";
const { describe, expect, it } = await import("vitest");
const { validateMemoryText } = await import("../src/tools/memory.js");

describe("persistent memory safety", () => {
  it("accepts ordinary useful notes", () => {
    expect(validateMemoryText("Prefers Vietnamese voice responses.")).toBe("Prefers Vietnamese voice responses.");
  });
  it("rejects credentials and bearer tokens", () => {
    expect(() => validateMemoryText("api_key=AIza123456789012345678901234")).toThrow();
    expect(() => validateMemoryText("Authorization: Bearer abcdef123")).toThrow();
    expect(() => validateMemoryText("eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.signatureValueLongEnough")).toThrow();
    expect(() => validateMemoryText("-----BEGIN PRIVATE KEY-----\nsecret material")).toThrow();
    expect(() => validateMemoryText("AKIA1234567890ABCDEF")).toThrow();
  });
  it("rejects empty and oversized content", () => {
    expect(() => validateMemoryText("   ")).toThrow();
    expect(() => validateMemoryText("x".repeat(2001))).toThrow();
  });
});
