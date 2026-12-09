import { createHash, timingSafeEqual } from "node:crypto";
import { SignJWT, jwtVerify } from "jose";
import type { Request, Response, NextFunction } from "express";
import { config } from "../config.js";
const jwtKey = new TextEncoder().encode(config.JWT_SECRET);
export function sha256Hex(value: string): string { return createHash("sha256").update(value, "utf8").digest("hex"); }
export function hashMatchesSecret(storedHash: string, suppliedSecret: string): boolean {
  if (!/^[a-f0-9]{64}$/i.test(storedHash)) return false;
  const expected = Buffer.from(storedHash, "hex");
  const actual = Buffer.from(sha256Hex(suppliedSecret), "hex");
  return expected.length === actual.length && timingSafeEqual(expected, actual);
}
export async function issueDeviceToken(deviceId: string): Promise<string> {
  return new SignJWT({ role: "device" }).setProtectedHeader({ alg: "HS256", typ: "JWT" })
    .setSubject(deviceId).setIssuedAt().setExpirationTime("15m")
    .setIssuer("ecc-shin-backend").setAudience("ecc-shin-device").sign(jwtKey);
}
export async function verifyDeviceToken(token: string): Promise<string> {
  const { payload } = await jwtVerify(token, jwtKey, { algorithms: ["HS256"], issuer: "ecc-shin-backend", audience: "ecc-shin-device" });
  if (payload.role !== "device" || typeof payload.sub !== "string" || !payload.sub) throw new Error("Invalid device token claims");
  return payload.sub;
}
declare global { namespace Express { interface Request { deviceId?: string } } }
export async function requireDevice(req: Request, res: Response, next: NextFunction): Promise<void> {
  const match = req.header("authorization")?.match(/^Bearer ([A-Za-z0-9._-]+)$/);
  if (!match) { res.status(401).json({ ok: false, error: { code: "unauthorized", message: "A valid device bearer token is required." } }); return; }
  try { req.deviceId = await verifyDeviceToken(match[1]!); next(); }
  catch { res.status(401).json({ ok: false, error: { code: "invalid_token", message: "The device token is invalid or expired." } }); }
}
