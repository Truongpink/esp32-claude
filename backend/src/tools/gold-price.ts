import { config } from "../config.js";
import { fetchValidatedPriceFeed } from "./price-feed.js";

const isOfficialGoldHost = (hostname: string) =>
  hostname === "sjc.com.vn" || hostname.endsWith(".sjc.com.vn");

export async function getGoldPrice(product: string) {
  return fetchValidatedPriceFeed({
    sourceUrl: config.GOLD_PRICE_SOURCE_URL,
    product,
    allowedHost: isOfficialGoldHost,
    staleAfterMs: 72 * 3600_000,
    feedName: "gold"
  });
}
