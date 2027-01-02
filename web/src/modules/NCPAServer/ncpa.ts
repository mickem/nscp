// What the NCPA server page knows about NCPAServer's settings
// (modules/NCPAServer/NCPAServer.cpp).
import { Settings, SettingsDescription } from "../../api/api.ts";
import { httpTlsKeys } from "../kit/httpTls.ts";
import { fixed, KeyTable, tableIni } from "../kit/keys.ts";
import type { Risk } from "../kit/RiskBanner.tsx";

export const NCPA_MODULE = "NCPAServer";
export const NCPA_PATH = "/settings/NCPA/server";
export const NCPA_LOG = `${NCPA_PATH}/log`;

export const NCPA_TABLE: KeyTable = {
  [NCPA_PATH]: {
    port: { builtIn: fixed("5693") },
    "allowed hosts": { builtIn: fixed("127.0.0.1"), inherits: true },
    "bind to": { builtIn: fixed(""), inherits: true },
    "cache allowed hosts": { builtIn: fixed("true"), inherits: true },
    threads: { builtIn: fixed("10") },
    token: { builtIn: fixed("") },
    "backup token": { builtIn: fixed("") },
    plugins: { builtIn: fixed("any") },
    "allow arguments": { builtIn: fixed("false") },
    "default units": { builtIn: fixed("Gi") },
    "expose version": { builtIn: fixed("true") },
    "auth rate limit max failures": { builtIn: fixed("10") },
    "auth rate limit block seconds": { builtIn: fixed("60") },
    ...httpTlsKeys(),
  },
  [NCPA_LOG]: {
    error: { builtIn: fixed("true") },
    info: { builtIn: fixed("false") },
    debug: { builtIn: fixed("false") },
  },
};

export function tokenRisk(token: string): Risk | null {
  return token === ""
    ? {
        severity: "warning",
        title: "No token: every request is refused",
        reason: "Set the token check_ncpa.py sends with -t (nscp ncpa token --set stores it hashed).",
      }
    : null;
}

const isTrue = (v: string) => v.toLowerCase() === "true" || v === "1";

// The built-in tree is answered by the agent's own checks and facts: cpu,
// memory, interface, services, processes and system/uptime by the system
// module's checks, disk by CheckDisk's check_drivesize, user by CheckSecurity's
// check_users, the rest of system by the system module's `os` facts, and a
// disk's options and limits by CheckDisk's `storage.volumes` facts. Both sets
// are off until switched on.
const SYSTEM_FACTS = /^\/settings\/system\/(windows|unix)\/facts$/;
const DISK_FACTS = "/settings/disk/facts";
const USERS_MODULE = "CheckSecurity";
const DISK_MODULE = "CheckDisk";

export interface TreeSources {
  // No system module is loaded: cpu, memory and system have nothing to answer from.
  systemMissing: boolean;
  // CheckSecurity is not loaded: user has nothing to answer from.
  usersMissing: boolean;
  // CheckDisk is not loaded: disk has nothing to answer from. False where the
  // build has no CheckDisk at all, as loading it cannot help there.
  diskMissing: boolean;
  // Where the `os` facts are switched on, when they are off; null when they
  // are on (or there is no system module to switch them on in).
  osFactsOff: { path: string } | null;
  // The same for the `storage.volumes` facts of CheckDisk.
  volumeFactsOff: { path: string } | null;
}

// `installed`: the ids of the modules this agent has, when known.
export function treeSources(descriptions: SettingsDescription[], installed?: string[]): TreeSources {
  const os = descriptions.find((d) => SYSTEM_FACTS.test(d.path) && d.key === "os");
  const usersMissing = !descriptions.some((d) => d.plugins.includes(USERS_MODULE));
  const diskMissing =
    (installed === undefined || installed.includes(DISK_MODULE)) &&
    !descriptions.some((d) => d.plugins.includes(DISK_MODULE));
  const volumes = descriptions.find((d) => d.path === DISK_FACTS && d.key === "storage.volumes");
  const whereOff = (d: SettingsDescription | undefined) =>
    d === undefined || isTrue(d.value || d.default_value || "false") ? null : { path: d.path };
  return {
    systemMissing: os === undefined,
    usersMissing,
    diskMissing,
    osFactsOff: whereOff(os),
    volumeFactsOff: whereOff(volumes),
  };
}

export function argumentsRisk(allow: string, plugins: string): Risk | null {
  if (!isTrue(allow)) return null;
  const scripts = plugins.trim() === "any" || plugins.trim() === "scripts";
  return {
    severity: scripts ? "error" : "warning",
    title: "Pollers can pass arguments",
    reason: scripts
      ? "Every caller with the token can run the exposed queries, external scripts included, with arguments of its choosing."
      : "Every caller with the token can run the exposed queries with arguments of its choosing.",
  };
}

export function ncpaIni(stored: Settings[] | undefined, includeDefaults: boolean): string {
  return tableIni(stored, NCPA_MODULE, NCPA_TABLE, includeDefaults);
}
