import { Router } from "express";
import { randomUUID } from "node:crypto";
import { z } from "zod";
import { requireDevice } from "../auth/device-auth.js";
import { getSupabase } from "../supabase/client.js";
import { executeTool, toolRequestSchema } from "../tools/index.js";
export const toolsRouter = Router();
toolsRouter.post("/v1/tools/execute", requireDevice, async (req, res) => {
  const parsed = toolRequestSchema.safeParse(req.body);
  if (!parsed.success) { res.status(400).json({ ok: false, error: { code: "invalid_request", message: "Provide a supported tool and valid input object." } }); return; }
  const suppliedId = z.string().uuid().safeParse(req.header("x-request-id"));
  const requestId = suppliedId.success ? req.header("x-request-id")! : randomUUID();
  const fetchedAt = new Date().toISOString();
  try {
    const data = await executeTool(parsed.data.tool, parsed.data.input);
    void getSupabase().from("tool_audit_logs").insert({ device_id: req.deviceId, tool_name: parsed.data.tool, status: "success", request_id: requestId });
    res.status(200).json({ ok: true, requestId, tool: parsed.data.tool, data, fetchedAt });
  } catch (error) {
    const err = error as Error & { status?: number; code?: string };
    void getSupabase().from("tool_audit_logs").insert({ device_id: req.deviceId, tool_name: parsed.data.tool, status: "error", request_id: requestId });
    const status = err.status && err.status >= 400 && err.status <= 599 ? err.status : 502;
    res.status(status).json({ ok: false, requestId, error: { code: err.code ?? "tool_execution_failed", message: err.message || "Tool execution failed." } });
  }
});
