import { randomBytes, createHash } from "node:crypto";
import { db } from "../src/firestore/client.js";

const deviceId = process.argv[2];
if (!deviceId || !/^[A-Za-z0-9._:-]{1,128}$/.test(deviceId)) {
  console.error("Usage: npm run provision:device -- <device-id>");
  process.exit(1);
}
const secret = randomBytes(32).toString("hex");
const credentialHash = createHash("sha256").update(secret, "utf8").digest("hex");
const now = new Date().toISOString();
await db().collection("devices").doc(deviceId).set({
  device_id: deviceId, credential_hash: credentialHash, is_active: true,
  created_at: now, updated_at: now
});
console.log("Device provisioned. Save this secret now; it is shown only once.");
console.log(`DEVICE_ID=${deviceId}`);
console.log(`DEVICE_SECRET=${secret}`);
process.exit(0);
