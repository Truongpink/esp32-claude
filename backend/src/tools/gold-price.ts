import { config } from "../config.js";
type PriceFeed = { product?: unknown; value?: unknown; unit?: unknown; effectiveAt?: unknown; sourceUrl?: unknown };
export async function getGoldPrice(product: string) {
  if (!config.GOLD_PRICE_SOURCE_URL) throw Object.assign(new Error("Official gold-price feed is not configured."), { status: 503, code: "gold_feed_not_configured" });
  const url = new URL(config.GOLD_PRICE_SOURCE_URL);
  if (url.protocol !== "https:" || !(url.hostname === "sjc.com.vn" || url.hostname.endsWith(".sjc.com.vn")))
    throw Object.assign(new Error("Gold-price feed must use the approved official HTTPS host."), { status: 503, code: "untrusted_gold_feed" });
  const response = await fetch(url, { headers: { accept: "application/json" }, signal: AbortSignal.timeout(10_000) });
  if (!response.ok) throw Object.assign(new Error("Official gold-price feed is unavailable."), { status: 502, code: "gold_feed_error" });
  const feed = await response.json() as PriceFeed;
  const value = typeof feed.value === "number" ? feed.value : Number.NaN;
  const effectiveAt = typeof feed.effectiveAt === "string" ? Date.parse(feed.effectiveAt) : Number.NaN;
  let source: URL | null = null;
  try { if (typeof feed.sourceUrl === "string") source = new URL(feed.sourceUrl); } catch { /* rejected below */ }
  if (!Number.isFinite(value) || value <= 0 || !Number.isFinite(effectiveAt) || typeof feed.product !== "string" || typeof feed.unit !== "string" ||
      !source || source.protocol !== "https:" || !(source.hostname === "sjc.com.vn" || source.hostname.endsWith(".sjc.com.vn")))
    throw Object.assign(new Error("Official gold feed did not match the validated data contract."), { status: 502, code: "invalid_gold_feed" });
  const age = Date.now() - effectiveAt;
  return { product: feed.product || product, value, unit: feed.unit, effectiveAt: new Date(effectiveAt).toISOString(), source: source.toString(), stale: age > 72 * 3600_000 || age < -300_000 };
}
