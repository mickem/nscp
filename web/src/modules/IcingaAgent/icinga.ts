// What the Icinga agent page knows about IcingaAgent's settings
// (modules/IcingaAgent).
import { Settings } from "../../api/api.ts";
import { fixed, KeyTable, tableIni } from "../kit/keys.ts";
import type { Risk } from "../kit/RiskBanner.tsx";

export const ICINGA_MODULE = "IcingaAgent";
export const ICINGA_PATH = "/settings/Icinga/agent";

export const ICINGA_TABLE: KeyTable = {
  [ICINGA_PATH]: {
    "parent host": { builtIn: fixed("") },
    "parent port": { builtIn: fixed("5665") },
    "parent endpoint": { builtIn: fixed("") },
    // The lower-cased host name, worked out by the agent.
    "endpoint name": { builtIn: fixed(""), computedDefault: true },
    "parent fingerprint": { builtIn: fixed("") },
    "second parent host": { builtIn: fixed("") },
    "second parent port": { builtIn: fixed("5665") },
    "second parent endpoint": { builtIn: fixed("") },
    "second parent fingerprint": { builtIn: fixed("") },
    "trust on first use": { builtIn: fixed("true") },
    ticket: { builtIn: fixed("") },
    "certificate directory": { builtIn: fixed("${certificate-path}/icinga") },
    "certificate request interval": { builtIn: fixed("86400") },
    "allow arguments": { builtIn: fixed("true") },
    "translate commands": { builtIn: fixed("true") },
    threads: { builtIn: fixed("4") },
    "tls version": { builtIn: fixed("1.2+") },
    "allowed ciphers": { builtIn: fixed("") },
  },
};

const isTrue = (v: string) => v.toLowerCase() === "true" || v === "1";

export function offNote(parentHost: string): Risk | null {
  return parentHost.trim() === ""
    ? {
        severity: "warning",
        title: "The agent is off",
        reason: "It connects to nothing until a parent host is set.",
      }
    : null;
}

// A parent presenting a certificate for any other name is refused, so with no
// parent endpoint every connection fails.
export function endpointProblem(parentHost: string, parentEndpoint: string): string | null {
  return parentHost.trim() !== "" && parentEndpoint.trim() === ""
    ? "The parent endpoint (the CN of the parent's certificate) is required; the agent refuses any parent without it."
    : null;
}

// The second parent of an HA zone: optional, but a host without the name
// to verify it by is refused, as is the first parent named twice.
export function secondParentProblem(
  parentEndpoint: string,
  secondHost: string,
  secondEndpoint: string,
): string | null {
  const host = secondHost.trim();
  const endpoint = secondEndpoint.trim();
  if (host !== "" && endpoint === "")
    return "The second parent endpoint (the CN of the second parent's certificate) is required with a second parent host.";
  if (host === "" && endpoint !== "")
    return "The second parent endpoint is set without a second parent host to connect to.";
  if (endpoint !== "" && endpoint === parentEndpoint.trim())
    return "The second parent endpoint names the first parent again; it has to be the other endpoint of the zone.";
  return null;
}

// Unverified when either parent the agent connects to is not pinned.
export function firstUseRisk(
  parentHost: string,
  trustOnFirstUse: string,
  fingerprint: string,
  secondHost = "",
  secondFingerprint = "",
): Risk | null {
  if (parentHost.trim() === "" || !isTrue(trustOnFirstUse)) return null;
  const unpinned =
    fingerprint.trim() === "" || (secondHost.trim() !== "" && secondFingerprint.trim() === "");
  if (!unpinned) return null;
  return {
    severity: "warning",
    title: "The first connection is not verified",
    reason:
      "Until the agent holds the Icinga CA it trusts whoever answers at the parent address, sends it the ticket, and takes its CA. Set the parent fingerprint - for each parent - to pin the parent from the start.",
  };
}

export function icingaIni(stored: Settings[] | undefined, includeDefaults: boolean): string {
  return tableIni(stored, ICINGA_MODULE, ICINGA_TABLE, includeDefaults);
}
