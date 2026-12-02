import { Router } from "express";
import { randomUUID } from "node:crypto";
import { z } from "zod";
import { requireDevice } from "../auth/device-auth.js";
import { getSupabase } from "../supabase/client.js";
import { executeTool, toolRequestSchema } from "../tools/index.js";

export const toolsRouter = Router();

async function recordToolAudit(deviceId: string | undefined, tool: string, status: "success" | "error", requestId: string) {
  try {
    const { error } = await getSupabase().from("tool_audit_logs").insert({
      device_id: deviceId,
      tool_name: tool,
      status,
      request_id: requestId
    });
    if (error) console.warn("Tool audit log write failed.", { requestId });
  } catch {
    console.warn("Tool audit log write failed.", { requestId });
  }
}

toolsRouter.post("/v1/tools/execute", requireDevice, async (req, res) => {
  const parsed = toolRequestSchema.safeParse(req.body);
  if (!parsed.success) {
    res.status(400).json({ ok: false, error: { code: "invalid_request", message: "Provide a supported tool and valid input object." } });
    return;
  }

  const suppliedId = z.string().uuid().safeParse(req.header("x-request-id"));
  const requestId = suppliedId.success ? req.header("x-request-id")! : randomUUID();
  const fetchedAt = new Date().toISOString();

  try {
    const data = await executeTool(parsed.data.tool, parsed.data.input);
    await recordToolAudit(req.deviceId, parsed.data.tool, "success", requestId);
    res.status(200).json({ ok: true, requestId, tool: parsed.data.tool, data, fetchedAt });
  } catch (error) {
    await recordToolAudit(req.deviceId, parsed.data.tool, "error", requestId);
    if (error instanceof z.ZodError) {
      res.status(400).json({ ok: false, requestId, error: { code: "invalid_tool_input", message: "The tool input did not match the required schema." } });
      return;
    }

    const err = error as Error & { status?: number; code?: string };
    const knownStatus = err.status && err.status >= 400 && err.status <= 599;
    const knownCode = typeof err.code === "string" && /^[a-z0-9_]{1,64}$/.test(err.code);
    const status = knownStatus ? err.status! : 502;
    const code = knownCode ? err.code! : "tool_execution_failed";
    const message = knownStatus && knownCode ? err.message : "Tool execution failed.";
    res.status(status).json({ ok: false, requestId, error: { code, message } });
  }
});
