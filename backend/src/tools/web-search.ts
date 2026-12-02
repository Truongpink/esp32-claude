import { config } from "../config.js";
type GroundingChunk = { web?: { uri?: string; title?: string } };
export async function webSearch(query: string) {
  if (!config.GEMINI_API_KEY) throw Object.assign(new Error("Web Search is not configured on this backend."), { status: 503, code: "search_not_configured" });
  const endpoint = `https://generativelanguage.googleapis.com/v1beta/models/${encodeURIComponent(config.GEMINI_SEARCH_MODEL)}:generateContent?key=${encodeURIComponent(config.GEMINI_API_KEY)}`;
  const response = await fetch(endpoint, {
    method: "POST", headers: { "content-type": "application/json" }, signal: AbortSignal.timeout(20_000),
    body: JSON.stringify({
      contents: [{ role: "user", parts: [{ text: `Search the web for this request. Summarize supported facts, distinguish uncertainty, and include dates when relevant. Request: ${query}` }] }],
      tools: [{ google_search: {} }], generationConfig: { temperature: 0.2, maxOutputTokens: 900 }
    })
  });
  if (!response.ok) throw Object.assign(new Error("The web search provider did not return a successful response."), { status: response.status === 429 ? 503 : 502, code: "search_provider_error" });
  const payload = await response.json() as { candidates?: Array<{ content?: { parts?: Array<{ text?: string }> }; groundingMetadata?: { groundingChunks?: GroundingChunk[] } }> };
  const candidate = payload.candidates?.[0];
  const answer = candidate?.content?.parts?.map(part => part.text ?? "").join("").trim();
  if (!answer) throw Object.assign(new Error("The search provider returned no answer."), { status: 502, code: "empty_search_result" });
  const sources = (candidate.groundingMetadata?.groundingChunks ?? [])
    .flatMap(chunk => chunk.web?.uri ? [{ title: chunk.web.title ?? chunk.web.uri, url: chunk.web.uri }] : [])
    .filter((item, index, all) => all.findIndex(other => other.url === item.url) === index).slice(0, 8);
  return { answer, sources, grounded: sources.length > 0 };
}
