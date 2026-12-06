/**
 * Exercises `nscp-proxmox-setup` (modules/CheckProxmox/nscp-proxmox-setup.in),
 * the on-node helper that creates the PVE user and token and configures
 * CheckProxmox, without a Proxmox VE host.
 *
 * The script is rendered from its template the way CMake renders it (the two
 * @...@ paths pointed at a temporary directory) and run with a PATH whose
 * first entry holds stubs:
 *
 *   - `pveum` / `pvesh` keep the users and tokens as files in a state
 *     directory and answer the way the script expects PVE to (the JSON
 *     listings of `pvesh get /access/users[/<user>/token]`, the JSON of
 *     `pveum user token add --output-format json`);
 *   - `id` says the caller is root and that the `nsclient` account exists;
 *   - `chown` records and does nothing, so the suite runs unprivileged
 *     (and fails on demand, to stand in for a secret that cannot be stored);
 *   - `nscp` hands the call to the real binary under test, with
 *     `--settings ini://<temporary ini>`, so the settings are written by the
 *     agent's own CLI;
 *   - `printf` records any call: the secret must only ever pass through the
 *     shell builtin, so an external printf seeing it would be a leak.
 *
 * Every stub appends its argv to one log, which is what "nothing showed the
 * secret on a command line" is asserted against.
 */
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

import { describeOnLinux } from "@fixtures/index";

jest.setTimeout(120_000);

const TEMPLATE = path.resolve(__dirname, "..", "modules", "CheckProxmox", "nscp-proxmox-setup.in");
const SECRET = "3c9d2f4e-7a1b-4e8c-9d0f-5b6a7c8d9e01";
const SECRET2 = "8f1e2d3c-4b5a-4968-8776-655443322110";

// The stubs log each argv as one line: the command name and its arguments
// separated by a unit separator, so arguments with spaces stay whole.
const SEP = "\x1f";

const STUB_PVEUM = `#!/bin/sh
printf 'pveum' >>"$STUB_LOG"; for a in "$@"; do printf '\\037%s' "$a" >>"$STUB_LOG"; done; printf '\\n' >>"$STUB_LOG"
st="$STUB_STATE"
case "$1 $2" in
"user add")
    [ -e "$st/user.$3" ] && { echo "create user failed: user '$3' already exists" >&2; exit 255; }
    : >"$st/user.$3" ;;
"acl modify") : ;;
"user delete") rm -f "$st/user.$3" "$st/token.$3!"* ;;
"user token")
    case "$3" in
    add)
        [ -e "$st/user.$4" ] || { echo "no such user ('$4')" >&2; exit 255; }
        [ -e "$st/token.$4!$5" ] && { echo "Token already exists." >&2; exit 255; }
        : >"$st/token.$4!$5"
        if [ "\${STUB_BAD_JSON:-0}" = 1 ]; then
            echo "something pveum did not use to print $STUB_SECRET"
        else
            echo '{"full-tokenid":"'"$4!$5"'","info":{"privsep":"0"},"value":"'"$STUB_SECRET"'"}'
        fi ;;
    remove)
        [ -e "$st/token.$4!$5" ] || { echo "no such token" >&2; exit 255; }
        rm -f "$st/token.$4!$5" ;;
    *) echo "stub pveum: unexpected $*" >&2; exit 2 ;;
    esac ;;
*) echo "stub pveum: unexpected $*" >&2; exit 2 ;;
esac
`;

const STUB_PVESH = `#!/bin/sh
printf 'pvesh' >>"$STUB_LOG"; for a in "$@"; do printf '\\037%s' "$a" >>"$STUB_LOG"; done; printf '\\n' >>"$STUB_LOG"
[ "$1" = get ] || { echo "stub pvesh: unexpected $*" >&2; exit 2; }
# The API cannot be asked at all: what pvesh says without quorum.
[ "\${STUB_PVESH_FAIL:-0}" = 1 ] && { echo "cluster not ready - no quorum?" >&2; exit 2; }
case "$2" in
/access/users)
    printf '['; sep=''
    for f in "$STUB_STATE"/user.*; do
        [ -e "$f" ] || continue
        printf '%s{"enable":1,"expire":0,"userid":"%s"}' "$sep" "\${f##*/user.}"; sep=','
    done
    echo ']'; exit 0 ;;
/access/users/*/token)
    rest=\${2#/access/users/}; user=\${rest%/token}
    [ -e "$STUB_STATE/user.$user" ] || { echo "no such user ('$user')" >&2; exit 2; }
    printf '['; sep=''
    for f in "$STUB_STATE/token.$user!"*; do
        [ -e "$f" ] || continue
        printf '%s{"expire":0,"privsep":0,"tokenid":"%s"}' "$sep" "\${f##*!}"; sep=','
    done
    echo ']'; exit 0 ;;
esac
echo "stub pvesh: unexpected $*" >&2
exit 2
`;

const STUB_ID = `#!/bin/sh
case "$*" in
-u) echo "\${STUB_UID:-0}" ;;
"-nG nsclient") [ "\${STUB_NO_ACCOUNT:-0}" = 1 ] && exit 1; echo "nsclient" ;;
"-gn nsclient") [ "\${STUB_NO_ACCOUNT:-0}" = 1 ] && exit 1; echo "nsclient" ;;
*) exec /usr/bin/id "$@" ;;
esac
`;

const STUB_CHOWN = `#!/bin/sh
printf 'chown' >>"$STUB_LOG"; for a in "$@"; do printf '\\037%s' "$a" >>"$STUB_LOG"; done; printf '\\n' >>"$STUB_LOG"
[ "\${STUB_CHOWN_FAIL:-0}" = 1 ] && { echo "chown: invalid group" >&2; exit 1; }
exit 0
`;

const STUB_PRINTF = `#!/bin/sh
/usr/bin/printf 'printf' >>"$STUB_LOG"; for a in "$@"; do /usr/bin/printf '\\037%s' "$a" >>"$STUB_LOG"; done; /usr/bin/printf '\\n' >>"$STUB_LOG"
exec /usr/bin/printf "$@"
`;

const STUB_NSCP = `#!/bin/sh
printf 'nscp' >>"$STUB_LOG"; for a in "$@"; do printf '\\037%s' "$a" >>"$STUB_LOG"; done; printf '\\n' >>"$STUB_LOG"
mode=$1; shift
exec "$REAL_NSCP" "$mode" --settings "ini://$STUB_INI" "$@"
`;

interface Env {
  root: string;
  bin: string; // stub directory, first on PATH
  sbin: string; // where the rendered script looks for nscp
  conf: string; // the configuration directory (token file, CA copy)
  state: string; // the stub PVE's users and tokens
  log: string;
  ini: string;
  pveCa: string;
  script: string;
}

interface Run {
  status: number | null;
  out: string; // stdout + stderr
  calls: string[][];
}

function writeExe(file: string, body: string): void {
  fs.writeFileSync(file, body, { mode: 0o755 });
}

function makeEnv(omit: string[] = []): Env {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-pve-setup-"));
  const e: Env = {
    root,
    bin: path.join(root, "bin"),
    sbin: path.join(root, "sbin"),
    conf: path.join(root, "etc"),
    state: path.join(root, "state"),
    log: path.join(root, "calls.log"),
    ini: path.join(root, "etc", "nsclient.ini"),
    pveCa: path.join(root, "pve-root-ca.pem"),
    script: path.join(root, "nscp-proxmox-setup"),
  };
  for (const d of [e.bin, e.sbin, e.conf, e.state]) fs.mkdirSync(d);
  fs.writeFileSync(e.log, "");
  fs.writeFileSync(e.ini, "[/modules]\n", { mode: 0o640 });
  fs.writeFileSync(e.pveCa, "-----BEGIN CERTIFICATE-----\nMIIBfake\n-----END CERTIFICATE-----\n");
  const stubs: Record<string, string> = {
    pveum: STUB_PVEUM,
    pvesh: STUB_PVESH,
    id: STUB_ID,
    chown: STUB_CHOWN,
    printf: STUB_PRINTF,
  };
  for (const [name, body] of Object.entries(stubs)) {
    if (!omit.includes(name)) writeExe(path.join(e.bin, name), body);
  }
  if (!omit.includes("nscp")) writeExe(path.join(e.sbin, "nscp"), STUB_NSCP);
  // Rendered as configure_file(@ONLY) would: only these two tokens.
  const tpl = fs.readFileSync(TEMPLATE, "utf8");
  writeExe(
    e.script,
    tpl.split("@NSCP_PKGSYSCONFDIR@").join(e.conf).split("@NSCP_SBINDIR@").join(e.sbin),
  );
  return e;
}

function run(e: Env, args: string[], extra: Record<string, string> = {}): Run {
  fs.writeFileSync(e.log, "");
  const r = spawnSync("/bin/sh", [e.script, "--pve-ca", e.pveCa, ...args], {
    encoding: "utf8",
    env: {
      PATH: `${e.bin}:/usr/bin:/bin`,
      LANG: "C",
      STUB_LOG: e.log,
      STUB_STATE: e.state,
      STUB_SECRET: SECRET,
      STUB_INI: e.ini,
      REAL_NSCP: process.env.NSCP_BIN ?? "nscp",
      ...extra,
    },
  });
  const calls = fs
    .readFileSync(e.log, "utf8")
    .split("\n")
    .filter((l) => l.length > 0)
    .map((l) => l.split(SEP));
  return { status: r.status, out: (r.stdout ?? "") + (r.stderr ?? ""), calls };
}

const pveumCalls = (r: Run) =>
  r.calls.filter((c) => c[0] === "pveum").map((c) => c.slice(1).join(" "));
const mutating = (r: Run) =>
  r.calls.filter((c) => c[0] === "pveum" || c[0] === "nscp" || c[0] === "chown");

/** The [/settings/proxmox] and [/modules] keys as the agent wrote them. */
function readIni(file: string): Record<string, Record<string, string>> {
  const out: Record<string, Record<string, string>> = {};
  let section = "";
  for (const raw of fs.readFileSync(file, "utf8").replace(/^﻿/, "").split(/\r?\n/)) {
    const line = raw.trim();
    if (!line || line.startsWith(";") || line.startsWith("#")) continue;
    const m = /^\[(.*)\]$/.exec(line);
    if (m) {
      section = m[1];
      out[section] = out[section] ?? {};
      continue;
    }
    const eq = line.indexOf("=");
    if (eq > 0) out[section][line.slice(0, eq).trim()] = line.slice(eq + 1).trim();
  }
  return out;
}

/** Every file under `dir` whose content contains `needle`. */
function filesContaining(dir: string, needle: string): string[] {
  const hits: string[] = [];
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, entry.name);
    if (entry.isDirectory()) hits.push(...filesContaining(p, needle));
    else if (entry.isFile() && fs.readFileSync(p, "utf8").includes(needle)) hits.push(p);
  }
  return hits;
}

const USER = "nscp@pve";
const TOKEN = "monitoring";
const BASE = ["--user", USER, "--token", TOKEN];

describeOnLinux("nscp-proxmox-setup (stubbed Proxmox VE)", () => {
  const envs: Env[] = [];
  const fresh = (omit: string[] = []) => {
    const e = makeEnv(omit);
    envs.push(e);
    return e;
  };
  afterAll(() => {
    for (const e of envs) fs.rmSync(e.root, { recursive: true, force: true });
  });

  it("creates the user, role and token, stores the secret 0640 and configures the module", () => {
    const e = fresh();
    const r = run(e, BASE);
    expect(r.out).toContain("Done.");
    expect(r.status).toBe(0);

    expect(pveumCalls(r)).toEqual([
      `user add ${USER} --comment NSClient++ monitoring`,
      `acl modify / --users ${USER} --roles PVEAuditor`,
      `user token add ${USER} ${TOKEN} --privsep 0 --comment NSClient++ on ${os.hostname()} --output-format json`,
    ]);

    const tokenFile = path.join(e.conf, "pve-token");
    expect(fs.readFileSync(tokenFile, "utf8")).toBe(`${SECRET}\n`);
    expect(fs.statSync(tokenFile).mode & 0o777).toBe(0o640);
    // Handed to the service group before it got its final name.
    const chowns = r.calls.filter((c) => c[0] === "chown");
    expect(
      chowns.some((c) => c[1] === "root:nsclient" && path.basename(c[2]).startsWith(".pve-token.")),
    ).toBe(true);
    // No temporary file is left behind.
    expect(fs.readdirSync(e.conf).filter((f) => f.startsWith(".pve-token."))).toEqual([]);

    const caCopy = path.join(e.conf, "pve-root-ca.pem");
    expect(fs.readFileSync(caCopy, "utf8")).toBe(fs.readFileSync(e.pveCa, "utf8"));
    expect(fs.statSync(caCopy).mode & 0o777).toBe(0o644);

    const ini = readIni(e.ini);
    expect(ini["/modules"]["CheckProxmox"]).toBe("enabled");
    expect(ini["/settings/proxmox"]).toMatchObject({
      url: "https://localhost:8006",
      "token id": `${USER}!${TOKEN}`,
      "token file": tokenFile,
      ca: caCopy,
      "verify mode": "peer",
    });
    expect(ini["/settings/proxmox"]["token secret"] ?? "").toBe("");
    expect(ini["/settings/proxmox"]["node"]).toBeUndefined();
    // The agent's own write kept the configuration's mode.
    expect(fs.statSync(e.ini).mode & 0o777).toBe(0o640);
  });

  it("never shows the secret: not in output, not on any command line, only in the token file", () => {
    const e = fresh();
    const r = run(e, BASE);
    expect(r.status).toBe(0);
    expect(r.out).not.toContain(SECRET);
    for (const c of r.calls) expect(c.join(" ")).not.toContain(SECRET);
    // printf is only ever the builtin.
    expect(r.calls.filter((c) => c[0] === "printf")).toEqual([]);
    expect(filesContaining(e.conf, SECRET)).toEqual([path.join(e.conf, "pve-token")]);
  });

  it("is idempotent: a second run reuses the user and token and keeps the secret", () => {
    const e = fresh();
    expect(run(e, BASE).status).toBe(0);
    const tokenFile = path.join(e.conf, "pve-token");
    const iniBefore = fs.readFileSync(e.ini, "utf8");

    const r = run(e, BASE, { STUB_SECRET: SECRET2 });
    expect(r.status).toBe(0);
    expect(pveumCalls(r)).toEqual([`acl modify / --users ${USER} --roles PVEAuditor`]);
    expect(r.out).toContain("exists and");
    expect(r.out).toContain("is up to date");
    expect(fs.readFileSync(tokenFile, "utf8")).toBe(`${SECRET}\n`);
    expect(fs.statSync(tokenFile).mode & 0o777).toBe(0o640);
    expect(fs.readFileSync(e.ini, "utf8")).toBe(iniBefore);
  });

  it("refuses to rotate silently when the token exists but its secret is not on this host", () => {
    const e = fresh();
    expect(run(e, BASE).status).toBe(0);
    fs.rmSync(path.join(e.conf, "pve-token"));

    const r = run(e, BASE, { STUB_SECRET: SECRET2 });
    expect(r.status).not.toBe(0);
    expect(r.out).toContain("--rotate");
    expect(pveumCalls(r).filter((c) => c.startsWith("user token"))).toEqual([]);
    expect(fs.existsSync(path.join(e.conf, "pve-token"))).toBe(false);
    expect(r.calls.filter((c) => c[0] === "nscp")).toEqual([]);
  });

  it("does not pair an existing token with a token file written for another one", () => {
    const e = fresh();
    expect(run(e, BASE).status).toBe(0);
    const tokenFile = path.join(e.conf, "pve-token");
    const iniBefore = fs.readFileSync(e.ini, "utf8");
    // A token created elsewhere in the cluster: it exists, and the token file
    // holds a secret - but the secret of `monitoring`, not of this one.
    fs.writeFileSync(path.join(e.state, `token.${USER}!shared`), "");

    const r = run(e, ["--user", USER, "--token", "shared"], { STUB_SECRET: SECRET2 });
    expect(r.status).not.toBe(0);
    expect(r.out).toContain("is not known to hold its secret");
    expect(r.out).toContain("--rotate");
    expect(pveumCalls(r).filter((c) => c.startsWith("user token"))).toEqual([]);
    expect(fs.readFileSync(tokenFile, "utf8")).toBe(`${SECRET}\n`);
    expect(fs.readFileSync(e.ini, "utf8")).toBe(iniBefore);
  });

  it("removes the new token again when its secret cannot be stored", () => {
    const e = fresh();
    const r = run(e, BASE, { STUB_CHOWN_FAIL: "1" });
    expect(r.status).not.toBe(0);
    expect(r.out).toContain("the token was removed again");
    expect(r.out).not.toContain(SECRET);
    expect(pveumCalls(r).slice(-1)).toEqual([`user token remove ${USER} ${TOKEN}`]);
    expect(fs.readdirSync(e.state)).toEqual([`user.${USER}`]);
    expect(filesContaining(e.conf, SECRET)).toEqual([]);
    expect(fs.readdirSync(e.conf).filter((f) => f.startsWith(".pve-token."))).toEqual([]);
    expect(r.calls.filter((c) => c[0] === "nscp")).toEqual([]);
    // Nothing is left that a second run would have to --rotate.
    expect(run(e, BASE).status).toBe(0);
  });

  it("stops rather than guess when PVE cannot be asked what exists", () => {
    const e = fresh();
    expect(run(e, BASE).status).toBe(0);
    const tokenFile = path.join(e.conf, "pve-token");
    const iniBefore = fs.readFileSync(e.ini, "utf8");

    for (const args of [BASE, [...BASE, "--rotate"], [...BASE, "--remove"]]) {
      const r = run(e, args, { STUB_PVESH_FAIL: "1", STUB_SECRET: SECRET2 });
      expect(r.status).toBe(1);
      expect(r.out).toContain("cannot list the PVE users");
      expect(pveumCalls(r)).toEqual([]);
      expect(fs.readFileSync(tokenFile, "utf8")).toBe(`${SECRET}\n`);
      expect(fs.readFileSync(e.ini, "utf8")).toBe(iniBefore);
    }
    expect(fs.readdirSync(e.state).sort()).toEqual([`token.${USER}!${TOKEN}`, `user.${USER}`]);
  });

  it("--rotate replaces the token and the stored secret", () => {
    const e = fresh();
    expect(run(e, BASE).status).toBe(0);

    const r = run(e, [...BASE, "--rotate"], { STUB_SECRET: SECRET2 });
    expect(r.status).toBe(0);
    expect(pveumCalls(r)).toEqual([
      `acl modify / --users ${USER} --roles PVEAuditor`,
      `user token remove ${USER} ${TOKEN}`,
      `user token add ${USER} ${TOKEN} --privsep 0 --comment NSClient++ on ${os.hostname()} --output-format json`,
    ]);
    expect(fs.readFileSync(path.join(e.conf, "pve-token"), "utf8")).toBe(`${SECRET2}\n`);
    expect(r.out).not.toContain(SECRET2);
  });

  it("--dry-run changes nothing and prints no secret", () => {
    const e = fresh();
    const iniBefore = fs.readFileSync(e.ini, "utf8");
    const r = run(e, [...BASE, "--dry-run"]);
    expect(r.status).toBe(0);
    expect(r.out).toContain("Dry run");
    expect(r.out).toContain(`would run: pveum user add ${USER}`);
    expect(r.out).toContain("would run: pveum user token add");
    expect(r.out).toContain("[/settings/proxmox] token id = nscp@pve!monitoring");
    expect(r.out).not.toContain(SECRET);
    // Only read-only lookups were made.
    expect(mutating(r)).toEqual([]);
    expect(r.calls.every((c) => c[0] === "pvesh" && c[1] === "get")).toBe(true);
    expect(fs.readdirSync(e.conf).sort()).toEqual(["nsclient.ini"]);
    expect(fs.readFileSync(e.ini, "utf8")).toBe(iniBefore);
    expect(fs.readdirSync(e.state)).toEqual([]);
  });

  it("defaults the token to one per node and sets node only when asked", () => {
    const e = fresh();
    const r = run(e, ["--node", "pve1"]);
    expect(r.status).toBe(0);
    const host = os
      .hostname()
      .split(".")[0]
      .replace(/[^A-Za-z0-9._-]/g, "_");
    const ini = readIni(e.ini);
    expect(ini["/settings/proxmox"]["token id"]).toBe(`nscp@pve!monitoring-${host}`);
    expect(ini["/settings/proxmox"]["node"]).toBe("pve1");
  });

  it("removes the token again when pveum's answer cannot be read, and stores nothing", () => {
    const e = fresh();
    const r = run(e, BASE, { STUB_BAD_JSON: "1" });
    expect(r.status).not.toBe(0);
    expect(r.out).toContain("could not read the secret");
    expect(r.out).not.toContain(SECRET);
    expect(pveumCalls(r).slice(-1)).toEqual([`user token remove ${USER} ${TOKEN}`]);
    expect(fs.existsSync(path.join(e.conf, "pve-token"))).toBe(false);
    expect(fs.readdirSync(e.conf).filter((f) => f.startsWith(".pve-token."))).toEqual([]);
    expect(r.calls.filter((c) => c[0] === "nscp")).toEqual([]);
  });

  it("--remove undoes the token, the files and the settings, and keeps the user", () => {
    const e = fresh();
    expect(run(e, BASE).status).toBe(0);
    const r = run(e, [...BASE, "--remove"]);
    expect(r.status).toBe(0);
    expect(pveumCalls(r)).toEqual([`user token remove ${USER} ${TOKEN}`]);
    expect(fs.existsSync(path.join(e.conf, "pve-token"))).toBe(false);
    expect(fs.existsSync(path.join(e.conf, "pve-root-ca.pem"))).toBe(false);
    const ini = readIni(e.ini);
    expect(ini["/modules"]["CheckProxmox"]).toBe("disabled");
    expect(ini["/settings/proxmox"]["token id"] ?? "").toBe("");
    expect(ini["/settings/proxmox"]["token file"] ?? "").toBe("");
    expect(fs.readdirSync(e.state)).toEqual([`user.${USER}`]);
  });

  it("--remove without options undoes the token the configuration names", () => {
    const e = fresh();
    const custom = path.join(e.conf, "other-token");
    expect(run(e, ["--user", "mon@pve", "--token", "agent1", "--token-file", custom]).status).toBe(
      0,
    );
    expect(fs.existsSync(custom)).toBe(true);

    const r = run(e, ["--remove"]);
    expect(r.status).toBe(0);
    expect(pveumCalls(r)).toEqual(["user token remove mon@pve agent1"]);
    expect(fs.existsSync(custom)).toBe(false);
    expect(fs.readdirSync(e.state)).toEqual(["user.mon@pve"]);
    const ini = readIni(e.ini);
    expect(ini["/modules"]["CheckProxmox"]).toBe("disabled");
    expect(ini["/settings/proxmox"]["token id"] ?? "").toBe("");
  });

  it("--remove refuses a token other than the configured one", () => {
    const e = fresh();
    expect(run(e, BASE).status).toBe(0);
    const iniBefore = fs.readFileSync(e.ini, "utf8");

    const r = run(e, ["--user", USER, "--token", "another", "--remove"]);
    expect(r.status).toBe(1);
    expect(r.out).toContain(`the configuration uses the token ${USER}!${TOKEN}`);
    expect(pveumCalls(r)).toEqual([]);
    expect(fs.existsSync(path.join(e.conf, "pve-token"))).toBe(true);
    expect(fs.readFileSync(e.ini, "utf8")).toBe(iniBefore);
    expect(fs.readdirSync(e.state).sort()).toEqual([`token.${USER}!${TOKEN}`, `user.${USER}`]);
  });

  it("refuses to run as anyone but root", () => {
    const e = fresh();
    const r = run(e, BASE, { STUB_UID: "1000" });
    expect(r.status).toBe(1);
    expect(r.out).toContain("must be run as root");
    expect(r.calls).toEqual([]);
  });

  it("refuses to run where there is no pveum", () => {
    const e = fresh(["pveum"]);
    const r = run(e, BASE);
    expect(r.status).toBe(1);
    expect(r.out).toContain("pveum not found");
    expect(r.calls).toEqual([]);
  });

  it("refuses to run when nscp is not installed", () => {
    const e = fresh(["nscp"]);
    const r = run(e, BASE);
    expect(r.status).toBe(1);
    expect(r.out).toContain("nscp not found");
    expect(r.calls).toEqual([]);
  });

  it("refuses to run without the service account", () => {
    const e = fresh();
    const r = run(e, BASE, { STUB_NO_ACCOUNT: "1" });
    expect(r.status).toBe(1);
    expect(r.out).toContain("no 'nsclient' account");
    expect(r.calls).toEqual([]);
  });

  it("rejects a token id the agent could not use", () => {
    const e = fresh();
    for (const args of [
      ["--user", "nscp"],
      ["--user", "a=b@pve"],
      ["--token", "1abc"],
      ["--token", "mon!x"],
      ["--url", "http://localhost:8006"],
    ]) {
      const r = run(e, args);
      expect(r.status).toBe(1);
      expect(r.calls).toEqual([]);
    }
  });
});
