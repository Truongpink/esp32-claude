import { applicationDefault, getApp, getApps, initializeApp } from "firebase-admin/app";
import { getFirestore } from "firebase-admin/firestore";
import { config } from "../config.js";

const app = getApps().length ? getApp() : initializeApp({
  credential: applicationDefault(),
  ...(config.GOOGLE_CLOUD_PROJECT ? { projectId: config.GOOGLE_CLOUD_PROJECT } : {})
});

export function db() {
  return getFirestore(app);
}
