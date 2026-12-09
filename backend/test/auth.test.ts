process.env.SUPABASE_URL = "https://example.supabase.co";
process.env.SUPABASE_SERVICE_ROLE_KEY = "test-service-role-key";
process.env.JWT_SECRET = "test-jwt-secret-that-is-at-least-32-characters-long";
const { describe, expect, it } = await import("vitest");
const { hashMatchesSecret, sha256Hex } = await import("../src/auth/device-auth.js");
describe("device credential hashing", () => {
  it("matches the provisioned SHA-256 digest", () => {
    const secret = "a-unique-device-secret-with-at-least-32-characters";
    expect(hashMatchesSecret(sha256Hex(secret), secret)).toBe(true);
  });
  it("rejects wrong secrets and malformed hashes", () => {
    expect(hashMatchesSecret(sha256Hex("expected-secret"), "wrong-secret")).toBe(false);
    expect(hashMatchesSecret("not-a-hash", "expected-secret")).toBe(false);
  });
});
