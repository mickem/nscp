// What the security page knows about CheckSecurity's settings
// (modules/CheckSecurity, include/check/path_access_policy.hpp).
import { fixed, KeyTable } from "../kit/keys.ts";
import type { Risk } from "../kit/RiskBanner.tsx";
import type { FileAccess } from "../CheckDisk/disk.ts";

export const SECURITY_MODULE = "CheckSecurity";
export const SECURITY_PATH = "/settings/security";
export const SECURITY_FILES = `${SECURITY_PATH}/files`;

export const SECURITY_TABLE: KeyTable = {
  [SECURITY_PATH]: {
    "file access": { builtIn: fixed("any") },
    "allowed files": { builtIn: fixed("") },
  },
};

export function accessRisk(mode: FileAccess | null, allowed: string): Risk | null {
  if (mode === null)
    return {
      severity: "warning",
      title: "The file access setting is not one the agent reads",
      reason: "The agent falls back to the named paths only, and logs the error. Pick a mode.",
    };
  if (mode === "any")
    return {
      severity: "warning",
      title: "Callers can describe any path",
      reason:
        "check_file_security takes any path a caller names: it reports the owner, permissions, size and timestamps, and with max-depth lists whole directory trees. Where callers pass arguments (NRPE with allow arguments, the REST API), restrict it to the paths you check.",
    };
  if (mode === "allowed" && allowed.trim() === "")
    return {
      severity: "warning",
      title: "No path is allowed",
      reason: "Every path that is not one of the named paths below is refused, and so is every service.",
    };
  return null;
}
