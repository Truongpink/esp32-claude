import { config } from "../config.js";
type PriceFeed = { product?: unknown; value?: unknown; unit?: unknown; effectiveAt?: unknown; sourceUrl?: unknown };
const approved = (host: string) => ["moit.gov.vn", "congthuong.vn"].some(domain => host === domain || host.endsWith(`.${domain}`));
export async function getFuelPrice(product: string) {
  if (!config.FUEL_PRICE_SOURCE_URL) throw Object.assign(new Error("Official fuel-price feed is not configured."), { status: 503, code: "fuel_feed_not_configured" });
  const url = new URL(config.FUEL_PRICE_SOURCE_URL);
  if (url.protocol !== "https:" || !approved(url.hostname))
    throw Object.assign(new Error("Fuel-price feed must use an approved official HTTPS host."), { status: 503, code: "untrusted_fuel_feed" });
  const response = await fetch(url, { headers: { accept: "application/json" }, signal: AbortSignal.timeout(10_000) });
  if (!response.ok) throw Object.assign(new Error("Official fuel-price feed is unavailable."), { status: 502, code: "fuel_feed_error" });
  const feed = await response.json() as PriceFeed;
  const value = typeof feed.value === "number" ? feed.value : Number.NaN;
  const effectiveAt = typeof feed.effectiveAt === "string" ? Date.parse(feed.effectiveAt) : Number.NaN;
  let source: URL | null = null;
  try { if (typeof feed.sourceUrl === "string") source = new URL(feed.sourceUrl); } catch { /* rejected below */ }
  if (!Number.isFinite(value) || value <= 0 || !Number.isFinite(effectiveAt) || typeof feed.product !== "string" || typeof feed.unit !== "string" ||
      !source || source.protocol !== "https:" || !approved(source.hostname))
    throw Object.assign(new Error("Official fuel feed did not match the validated data contract."), { status: 502, code: "invalid_fuel_feed" });
  const age = Date.now() - effectiveAt;
  return { product: feed.product || product, value, unit: feed.unit, effectiveAt: new Date(effectiveAt).toISOString(), source: source.toString(), stale: age > 30 * 24 * 3600_000 || age < -300_000 };
}
