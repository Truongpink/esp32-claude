type PriceFeedOptions = {
  sourceUrl: string | undefined;
  product: string;
  allowedHost: (hostname: string) => boolean;
  staleAfterMs: number;
  feedName: "gold" | "fuel";
};

type PriceFeed = {
  product: string;
  value: number;
  unit: string;
  effectiveAt: string;
  source: string;
  stale: boolean;
};

const MAX_FEED_BYTES = 16 * 1024;
const FEED_TIMEOUT_MS = 10_000;

function feedError(message: string, status: number, code: string): Error & { status: number; code: string } {
  return Object.assign(new Error(message), { status, code });
}

function trustedHttpsUrl(value: string, allowedHost: (hostname: string) => boolean): URL {
  let url: URL;
  try {
    url = new URL(value);
  } catch {
    throw feedError("The configured official price feed URL is invalid.", 503, "invalid_price_feed_url");
  }
  if (url.protocol !== "https:" || url.username || url.password || (url.port && url.port !== "443") || !allowedHost(url.hostname)) {
    throw feedError("The configured price feed must use an approved official HTTPS host.", 503, "untrusted_price_feed");
  }
  return url;
}

async function readLimitedJson(response: Response): Promise<unknown> {
  const contentType = response.headers.get("content-type")?.split(";")[0]?.trim().toLowerCase();
  if (!contentType || (contentType !== "application/json" && !contentType.endsWith("+json"))) {
    throw feedError("The official price feed returned an unsupported content type.", 502, "invalid_price_feed");
  }
  const declaredLength = Number(response.headers.get("content-length"));
  if (Number.isFinite(declaredLength) && declaredLength > MAX_FEED_BYTES) {
    throw feedError("The official price feed response is too large.", 502, "price_feed_too_large");
  }
  if (!response.body) throw feedError("The official price feed returned an empty response.", 502, "invalid_price_feed");

  const reader = response.body.getReader();
  const chunks: Uint8Array[] = [];
  let total = 0;
  try {
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      total += value.byteLength;
      if (total > MAX_FEED_BYTES) {
        await reader.cancel().catch(() => undefined);
        throw feedError("The official price feed response is too large.", 502, "price_feed_too_large");
      }
      chunks.push(value);
    }
  } finally {
    reader.releaseLock();
  }

  const bytes = new Uint8Array(total);
  let offset = 0;
  for (const chunk of chunks) {
    bytes.set(chunk, offset);
    offset += chunk.byteLength;
  }
  try {
    return JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(bytes)) as unknown;
  } catch {
    throw feedError("The official price feed returned invalid JSON.", 502, "invalid_price_feed");
  }
}

function normalizedProduct(value: string): string {
  return value.normalize("NFKC").trim().replace(/\s+/g, " ").toLocaleLowerCase("en");
}

export async function fetchValidatedPriceFeed(options: PriceFeedOptions): Promise<PriceFeed> {
  const { sourceUrl, product, allowedHost, staleAfterMs, feedName } = options;
  if (!sourceUrl) {
    throw feedError(`Official ${feedName}-price feed is not configured.`, 503, `${feedName}_feed_not_configured`);
  }

  const url = trustedHttpsUrl(sourceUrl, allowedHost);
  let response: Response;
  try {
    response = await fetch(url, {
      headers: { accept: "application/json" },
      redirect: "manual",
      signal: AbortSignal.timeout(FEED_TIMEOUT_MS)
    });
  } catch (error) {
    const timedOut = error instanceof Error && (error.name === "TimeoutError" || error.name === "AbortError");
    throw feedError(
      timedOut ? "The official price feed request timed out." : "The official price feed is unavailable.",
      timedOut ? 504 : 502,
      timedOut ? `${feedName}_feed_timeout` : `${feedName}_feed_error`
    );
  }

  if (response.status >= 300 && response.status < 400) {
    throw feedError("Redirects from official price feeds are not permitted.", 502, "price_feed_redirect_rejected");
  }
  if (!response.ok) {
    throw feedError("The official price feed is unavailable.", 502, `${feedName}_feed_error`);
  }

  const payload = await readLimitedJson(response);
  if (!payload || typeof payload !== "object" || Array.isArray(payload)) {
    throw feedError("The official price feed did not match the required data contract.", 502, "invalid_price_feed");
  }
  const feed = payload as Record<string, unknown>;
  const feedProduct = typeof feed.product === "string" ? feed.product.trim() : "";
  const unit = typeof feed.unit === "string" ? feed.unit.trim() : "";
  const value = feed.value;
  const effectiveAt = typeof feed.effectiveAt === "string" ? feed.effectiveAt : "";
  const timestamp = Date.parse(effectiveAt);
  let source: URL;
  try {
    source = new URL(typeof feed.sourceUrl === "string" ? feed.sourceUrl : "");
  } catch {
    throw feedError("The official price feed source URL is invalid.", 502, "invalid_price_feed");
  }

  const isoTimestamp = /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:Z|[+-]\d{2}:\d{2})$/;
  if (
    !feedProduct ||
    normalizedProduct(feedProduct) !== normalizedProduct(product) ||
    typeof value !== "number" ||
    !Number.isFinite(value) ||
    value <= 0 ||
    !unit ||
    unit.length > 32 ||
    !isoTimestamp.test(effectiveAt) ||
    !Number.isFinite(timestamp) ||
    !allowedHost(source.hostname) ||
    source.protocol !== "https:" ||
    source.username ||
    source.password ||
    (source.port && source.port !== "443")
  ) {
    throw feedError("The official price feed did not match the validated data contract.", 502, "invalid_price_feed");
  }

  const age = Date.now() - timestamp;
  return {
    product: feedProduct,
    value,
    unit,
    effectiveAt: new Date(timestamp).toISOString(),
    source: source.toString(),
    stale: age > staleAfterMs || age < -300_000
  };
}
