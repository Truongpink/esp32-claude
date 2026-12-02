import { config } from "../config.js";
import { fetchValidatedPriceFeed } from "./price-feed.js";

const isOfficialFuelHost = (hostname: string) =>
  ["moit.gov.vn", "congthuong.vn"].some(domain => hostname === domain || hostname.endsWith(`.${domain}`));

export async function getFuelPrice(product: string) {
  return fetchValidatedPriceFeed({
    sourceUrl: config.FUEL_PRICE_SOURCE_URL,
    product,
    allowedHost: isOfficialFuelHost,
    staleAfterMs: 30 * 24 * 3600_000,
    feedName: "fuel"
  });
}
