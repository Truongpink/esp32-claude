process.env.SUPABASE_URL = "https://example.supabase.co";
process.env.SUPABASE_SERVICE_ROLE_KEY = "test-service-role-key";
process.env.JWT_SECRET = "test-jwt-secret-that-is-at-least-32-characters-long";

const { afterEach, describe, expect, it, vi } = await import("vitest");
const { fetchValidatedPriceFeed } = await import("../src/tools/price-feed.js");

const isGoldHost = (hostname: string) => hostname === "sjc.com.vn" || hostname.endsWith(".sjc.com.vn");
const validFeed = (overrides: Record<string, unknown> = {}) => ({
  product: "SJC",
  value: 82_500_000,
  unit: "VND/lượng",
  effectiveAt: "2026-12-02T08:00:00Z",
  sourceUrl: "https://sjc.com.vn/prices",
  ...overrides
});
const jsonResponse = (body: unknown, init: ResponseInit = {}) =>
  new Response(JSON.stringify(body), { status: 200, headers: { "content-type": "application/json" }, ...init });
const options = {
  sourceUrl: "https://sjc.com.vn/api/prices",
  product: "SJC",
  allowedHost: isGoldHost,
  staleAfterMs: 72 * 60 * 60 * 1000,
  feedName: "gold" as const
};

afterEach(() => vi.unstubAllGlobals());

describe("official price feed security", () => {
  it("fetches only with redirects disabled and accepts a matching valid feed", async () => {
    const fetchMock = vi.fn().mockResolvedValue(jsonResponse(validFeed()));
    vi.stubGlobal("fetch", fetchMock);

    const result = await fetchValidatedPriceFeed(options);

    expect(fetchMock).toHaveBeenCalledWith(expect.any(URL), expect.objectContaining({ redirect: "manual" }));
    expect(result.product).toBe("SJC");
    expect(result.value).toBe(82_500_000);
    expect(result.source).toBe("https://sjc.com.vn/prices");
  });

  it("rejects an unapproved configured host before making a request", async () => {
    const fetchMock = vi.fn();
    vi.stubGlobal("fetch", fetchMock);

    await expect(fetchValidatedPriceFeed({ ...options, sourceUrl: "https://sjc.com.vn.attacker.test/feed" }))
      .rejects.toMatchObject({ code: "untrusted_price_feed" });
    expect(fetchMock).not.toHaveBeenCalled();
  });

  it("rejects redirects instead of following them", async () => {
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue(new Response(null, {
      status: 302,
      headers: { location: "https://attacker.test/collect" }
    })));

    await expect(fetchValidatedPriceFeed(options)).rejects.toMatchObject({ code: "price_feed_redirect_rejected" });
  });

  it("rejects a feed for a different requested product", async () => {
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue(jsonResponse(validFeed({ product: "DOJI" }))));

    await expect(fetchValidatedPriceFeed(options)).rejects.toMatchObject({ code: "invalid_price_feed" });
  });

  it("rejects an unapproved source URL inside the feed", async () => {
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue(jsonResponse(validFeed({ sourceUrl: "https://attacker.test/fake" }))));

    await expect(fetchValidatedPriceFeed(options)).rejects.toMatchObject({ code: "invalid_price_feed" });
  });

  it("rejects a response larger than the configured limit", async () => {
    const oversized = "x".repeat(17 * 1024);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue(new Response(oversized, {
      status: 200,
      headers: { "content-type": "application/json" }
    })));

    await expect(fetchValidatedPriceFeed(options)).rejects.toMatchObject({ code: "price_feed_too_large" });
  });

  it("rejects non-JSON and invalid price values", async () => {
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue(new Response("not json", {
      status: 200,
      headers: { "content-type": "text/plain" }
    })));
    await expect(fetchValidatedPriceFeed(options)).rejects.toMatchObject({ code: "invalid_price_feed" });

    vi.stubGlobal("fetch", vi.fn().mockResolvedValue(jsonResponse(validFeed({ value: -1 }))));
    await expect(fetchValidatedPriceFeed(options)).rejects.toMatchObject({ code: "invalid_price_feed" });
  });

  it("maps network timeouts to a safe timeout error", async () => {
    const timeout = Object.assign(new Error("internal timeout details"), { name: "TimeoutError" });
    vi.stubGlobal("fetch", vi.fn().mockRejectedValue(timeout));

    await expect(fetchValidatedPriceFeed(options)).rejects.toMatchObject({
      status: 504,
      code: "gold_feed_timeout",
      message: "The official price feed request timed out."
    });
  });
});
