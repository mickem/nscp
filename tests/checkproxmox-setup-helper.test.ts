/**
 * Runs `nscp-proxmox-setup` (modules/CheckProxmox/nscp-proxmox-setup.in)
 * without a Proxmox VE host. The script is rendered the way CMake renders it,
 * with its paths pointed at a temporary directory, and run with stubs first
 * on PATH: `pveum`/`pvesh` keep users and tokens as files, `id` says the
 * caller is root, `chown` does nothing (or fails on demand), `printf` records
 * any call (the secret may only pass through the shell builtin), `openssl`
 * plays pveproxy for `s_client` and hands everything else (reading the
 * certificates the test generates) to the real openssl, and `nscp` hands
 * over to the real binary with a temporary ini. Every stub logs its argv,
 * which is what "the secret was on no command line" is asserted on.
 */
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

import { describeOnLinux } from "@fixtures/index";

jest.setTimeout(120_000);

const TEMPLATE = path.resolve(__dirname, "..", "modules", "CheckProxmox", "nscp-proxmox-setup.in");
const SECRET = "3c9d2f4e-7a1b-4e8c-9d0f-5b6a7c8d9e01";
const PVE_CA = "/etc/pve/pve-root-ca.pem";
const CUSTOM_CERT = "/etc/pve/local/pveproxy-ssl.pem";
const SYSTEM_CA = "/etc/ssl/certs/ca-certificates.crt";

function which(cmd: string): string | undefined {
  const r = spawnSync("/bin/sh", ["-c", `command -v ${cmd}`], { encoding: "utf8" });
  return r.status === 0 ? r.stdout.trim() : undefined;
}
const REAL_OPENSSL = which("openssl") ?? "openssl";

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
"user token")
    case "$3" in
    add)
        [ -e "$st/user.$4" ] || { echo "no such user ('$4')" >&2; exit 255; }
        [ -e "$st/token.$4!$5" ] && { echo "Token already exists." >&2; exit 255; }
        : >"$st/token.$4!$5"
        echo '{"full-tokenid":"'"$4!$5"'","info":{"privsep":"0"},"value":"'"$STUB_SECRET"'"}' ;;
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

// pveproxy for `s_client`: the handshake verifies when the CA given is
// $STUB_TLS_CA and the name checked is one of $STUB_TLS_NAMES; what it serves
// is $STUB_TLS_CERT. Everything else is the real openssl.
const STUB_OPENSSL = `#!/bin/sh
printf 'openssl' >>"$STUB_LOG"; for a in "$@"; do printf '\\037%s' "$a" >>"$STUB_LOG"; done; printf '\\n' >>"$STUB_LOG"
[ "$1" = s_client ] || exec "$REAL_OPENSSL" "$@"
shift
connect=''; ca=''; name=''; stop=0
while [ "$#" -gt 0 ]; do
    case "$1" in
    -connect) connect=$2; shift 2 ;;
    -CAfile | -CApath) ca=$2; shift 2 ;;
    -verify_hostname | -verify_ip) name=$2; shift 2 ;;
    -verify_return_error) stop=1; shift ;;
    *) echo "stub openssl: unexpected s_client option $1" >&2; exit 2 ;;
    esac
done
[ "\${STUB_TLS_DOWN:-0}" = 1 ] && { echo "connect:errno=111" >&2; exit 1; }
[ "\${connect##*:}" = "\${STUB_TLS_PORT:-8006}" ] || { echo "connect:errno=111" >&2; exit 1; }
echo "CONNECTED(00000003)"
code="20 (unable to get local issuer certificate)"
if [ "$ca" = "$STUB_TLS_CA" ]; then
    code="62 (hostname mismatch)"
    for n in $STUB_TLS_NAMES; do [ "$n" = "$name" ] && code="0 (ok)"; done
fi
if [ "$code" != "0 (ok)" ] && [ "$stop" = 1 ]; then
    echo "Verify return code: $code"
    exit 1
fi
cat "$STUB_TLS_CERT"
echo "Verify return code: $code"
exit 0
`;

const STUB_NSCP = `#!/bin/sh
printf 'nscp' >>"$STUB_LOG"; for a in "$@"; do printf '\\037%s' "$a" >>"$STUB_LOG"; done; printf '\\n' >>"$STUB_LOG"
mode=$1; shift
exec "$REAL_NSCP" "$mode" --settings "ini://$STUB_INI" "$@"
`;

// Real certificates, made once with the real openssl: what the stub serves,
// and what the script reads names from.
let certDir = "";
const certCache = new Map<string, string>();
function makeCert(subject: string, sans?: string): string {
  const key = `${subject}|${sans ?? ""}`;
  const known = certCache.get(key);
  if (known) return known;
  if (!certDir) certDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-pve-certs-"));
  const n = certCache.size;
  const out = path.join(certDir, `cert${n}.pem`);
  const args = [
    "req",
    "-x509",
    "-newkey",
    "ec",
    "-pkeyopt",
    "ec_paramgen_curve:prime256v1",
    "-nodes",
  ];
  args.push(
    "-keyout",
    path.join(certDir, `key${n}.pem`),
    "-out",
    out,
    "-days",
    "2",
    "-subj",
    subject,
  );
  if (sans) args.push("-addext", `subjectAltName=${sans}`);
  const r = spawnSync(REAL_OPENSSL, args, { encoding: "utf8" });
  if (r.status !== 0) throw new Error(`openssl req failed: ${r.stderr}`);
  certCache.set(key, out);
  return out;
}
// What Proxmox VE generates (pve-ssl.pem): the node and localhost.
const generatedCert = () =>
  makeCert(
    "/OU=PVE Cluster Node/CN=pve1.example.org",
    "IP:127.0.0.1,DNS:localhost,DNS:pve1,DNS:pve1.example.org",
  );
// An ACME one: a wildcard first, then the node's name; the CN is another name.
const acmeCert = () => makeCert("/CN=www.example.org", "DNS:*.example.org,DNS:pve1.example.org");
const wildcardCert = () => makeCert("/CN=*.example.org", "DNS:*.example.org");
const cnOnlyCert = () => makeCert("/CN=pve2.example.org");

interface Env {
  root: string;
  bin: string; // stub directory, first on PATH
  sbin: string; // where the rendered script looks for nscp
  conf: string; // the configuration directory (token file, CA copy)
  state: string; // the stub PVE's users and tokens
  log: string;
  ini: string;
  pveCa: string;
  customCert: string; // pveproxy-ssl.pem: created only for a custom certificate
  systemCa: string;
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
    customCert: path.join(root, "pveproxy-ssl.pem"),
    systemCa: path.join(root, "ca-certificates.crt"),
    script: path.join(root, "nscp-proxmox-setup"),
  };
  for (const d of [e.bin, e.sbin, e.conf, e.state]) fs.mkdirSync(d);
  fs.writeFileSync(e.log, "");
  fs.writeFileSync(e.ini, "[/modules]\n", { mode: 0o640 });
  fs.writeFileSync(e.pveCa, "-----BEGIN CERTIFICATE-----\nMIIBfake\n-----END CERTIFICATE-----\n");
  fs.writeFileSync(
    e.systemCa,
    "-----BEGIN CERTIFICATE-----\nMIIBsystem\n-----END CERTIFICATE-----\n",
  );
  const stubs: Record<string, string> = {
    pveum: STUB_PVEUM,
    pvesh: STUB_PVESH,
    id: STUB_ID,
    chown: STUB_CHOWN,
    printf: STUB_PRINTF,
    openssl: STUB_OPENSSL,
  };
  for (const [name, body] of Object.entries(stubs)) {
    if (!omit.includes(name)) writeExe(path.join(e.bin, name), body);
  }
  if (!omit.includes("nscp")) writeExe(path.join(e.sbin, "nscp"), STUB_NSCP);
  // Rendered as configure_file(@ONLY) would: only these two tokens. The CA
  // source, the custom certificate and the system bundle are not options of
  // the script, so the test moves them the same way.
  const tpl = fs.readFileSync(TEMPLATE, "utf8");
  expect(tpl).toContain(`CA_SOURCE='${PVE_CA}'`);
  expect(tpl).toContain(`CUSTOM_CERT='${CUSTOM_CERT}'`);
  expect(tpl).toContain(`SYSTEM_CA='${SYSTEM_CA}'`);
  writeExe(
    e.script,
    tpl
      .split("@NSCP_PKGSYSCONFDIR@")
      .join(e.conf)
      .split("@NSCP_SBINDIR@")
      .join(e.sbin)
      .split(PVE_CA)
      .join(e.pveCa)
      .split(CUSTOM_CERT)
      .join(e.customCert)
      .split(SYSTEM_CA)
      .join(e.systemCa),
  );
  return e;
}

function run(e: Env, args: string[], extra: Record<string, string> = {}): Run {
  fs.writeFileSync(e.log, "");
  const r = spawnSync("/bin/sh", [e.script, ...args], {
    encoding: "utf8",
    env: {
      PATH: `${e.bin}:/usr/bin:/bin`,
      LANG: "C",
      STUB_LOG: e.log,
      STUB_STATE: e.state,
      STUB_SECRET: SECRET,
      STUB_INI: e.ini,
      REAL_NSCP: process.env.NSCP_BIN ?? "nscp",
      REAL_OPENSSL,
      // The certificate Proxmox VE generates: localhost, signed by the
      // cluster CA.
      STUB_TLS_CA: e.pveCa,
      STUB_TLS_NAMES: "localhost 127.0.0.1",
      STUB_TLS_CERT: generatedCert(),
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
    if (certDir) fs.rmSync(certDir, { recursive: true, force: true });
  });
  /** An environment whose pveproxy serves `cert` from pveproxy-ssl.pem. */
  const custom = (cert: string) => {
    const e = fresh();
    fs.copyFileSync(cert, e.customCert);
    return e;
  };
  const sClients = (r: Run) =>
    r.calls
      .filter((c) => c[0] === "openssl" && c[1] === "s_client")
      .map((c) => c.slice(2).join(" "));
  /** Nothing was created in PVE, written to the configuration or copied. */
  const nothingChanged = (e: Env, r: Run) => {
    expect(r.out).toContain("Nothing was changed");
    expect(pveumCalls(r)).toEqual([]);
    expect(mutating(r)).toEqual([]);
    expect(fs.readdirSync(e.state)).toEqual([]);
    expect(fs.readdirSync(e.conf)).toEqual(["nsclient.ini"]);
  };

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

    // The url was checked against the cluster CA before the token existed.
    expect(sClients(r)).toEqual([
      `-connect localhost:8006 -CAfile ${e.pveCa} -verify_hostname localhost -verify_return_error`,
    ]);
    expect(r.calls.findIndex((c) => c[0] === "openssl" && c[1] === "s_client")).toBeLessThan(
      r.calls.findIndex((c) => c[0] === "pveum"),
    );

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

    // The secret is in the token file and nowhere else: not in the output,
    // not on any command line, and printf was only ever the builtin.
    expect(r.out).not.toContain(SECRET);
    for (const c of r.calls) expect(c.join(" ")).not.toContain(SECRET);
    expect(r.calls.filter((c) => c[0] === "printf")).toEqual([]);
    expect(filesContaining(e.conf, SECRET)).toEqual([tokenFile]);
  });

  it("stops, changing nothing, when the token already exists", () => {
    const e = fresh();
    expect(run(e, BASE).status).toBe(0);
    const tokenFile = path.join(e.conf, "pve-token");
    const iniBefore = fs.readFileSync(e.ini, "utf8");

    const r = run(e, BASE);
    expect(r.status).toBe(1);
    expect(r.out).toContain("already exists");
    expect(r.out).toContain(`pveum user token remove ${USER} ${TOKEN}`);
    expect(r.out).toContain("Nothing was changed");
    expect(mutating(r)).toEqual([]);
    expect(fs.readFileSync(tokenFile, "utf8")).toBe(`${SECRET}\n`);
    expect(fs.readFileSync(e.ini, "utf8")).toBe(iniBefore);
  });

  it("stops rather than guess when PVE cannot be asked what exists", () => {
    const e = fresh();
    const r = run(e, BASE, { STUB_PVESH_FAIL: "1" });
    expect(r.status).toBe(1);
    expect(r.out).toContain("cannot list the PVE users");
    expect(mutating(r)).toEqual([]);
    expect(fs.readdirSync(e.state)).toEqual([]);
    expect(fs.readdirSync(e.conf)).toEqual(["nsclient.ini"]);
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
    // Nothing is left that would make a second run stop at "already exists".
    expect(run(e, BASE).status).toBe(0);
  });

  it("--dry-run changes nothing; the token defaults to one per node", () => {
    const e = fresh();
    const iniBefore = fs.readFileSync(e.ini, "utf8");
    const r = run(e, ["--node", "pve1", "--dry-run"]);
    expect(r.status).toBe(0);
    const host = os
      .hostname()
      .split(".")[0]
      .replace(/[^A-Za-z0-9._-]/g, "_");
    expect(r.out).toContain(`would run: pveum user add ${USER}`);
    expect(r.out).toContain(`would run: pveum user token add ${USER} monitoring-${host}`);
    expect(r.out).toContain(`[/settings/proxmox] token id = ${USER}!monitoring-${host}`);
    expect(r.out).toContain("[/settings/proxmox] node = pve1");
    // Only read-only lookups were made: the listings and the TLS check.
    expect(r.calls.every((c) => (c[0] === "pvesh" && c[1] === "get") || c[0] === "openssl")).toBe(
      true,
    );
    expect(r.out).toContain("[/settings/proxmox] url = https://localhost:8006");
    expect(fs.readdirSync(e.conf)).toEqual(["nsclient.ini"]);
    expect(fs.readFileSync(e.ini, "utf8")).toBe(iniBefore);
    expect(fs.readdirSync(e.state)).toEqual([]);
  });

  it("uses a name from a custom certificate and the system CA bundle, and copies no cluster CA", () => {
    const e = custom(acmeCert());
    const r = run(e, BASE, {
      STUB_TLS_CA: e.systemCa,
      STUB_TLS_NAMES: "pve1.example.org",
      STUB_TLS_CERT: acmeCert(),
    });
    expect(r.out).toContain("Done.");
    expect(r.status).toBe(0);
    expect(r.out).toContain("custom certificate");
    // The DNS name: not the wildcard before it, not the CN.
    expect(sClients(r)).toEqual([
      `-connect pve1.example.org:8006 -CAfile ${e.systemCa} -verify_hostname pve1.example.org -verify_return_error`,
    ]);
    expect(pveumCalls(r).length).toBe(3);
    expect(fs.existsSync(path.join(e.conf, "pve-root-ca.pem"))).toBe(false);
    expect(
      r.calls.filter((c) => c[0] === "chown" && c[2] === path.join(e.conf, "pve-root-ca.pem")),
    ).toEqual([]);
    expect(readIni(e.ini)["/settings/proxmox"]).toMatchObject({
      url: "https://pve1.example.org:8006",
      ca: e.systemCa,
      "verify mode": "peer",
    });
    // Used where it is, not copied or touched.
    expect(fs.readFileSync(e.systemCa, "utf8")).toContain("MIIBsystem");
  });

  it("falls back to the subject CN of a custom certificate without a DNS name", () => {
    const e = custom(cnOnlyCert());
    const r = run(e, [...BASE, "--dry-run"], {
      STUB_TLS_CA: e.systemCa,
      STUB_TLS_NAMES: "pve2.example.org",
      STUB_TLS_CERT: cnOnlyCert(),
    });
    expect(r.status).toBe(0);
    expect(r.out).toContain("[/settings/proxmox] url = https://pve2.example.org:8006");
    expect(r.out).toContain(`[/settings/proxmox] ca = ${e.systemCa}`);
    expect(r.out).not.toContain("would run: cp");
  });

  it("stops, changing nothing, when a custom certificate only carries wildcards", () => {
    const e = custom(wildcardCert());
    const r = run(e, BASE, {
      STUB_TLS_CA: e.systemCa,
      STUB_TLS_NAMES: "pve1.example.org",
      STUB_TLS_CERT: wildcardCert(),
    });
    expect(r.status).toBe(1);
    expect(r.out).toContain("names no host to call");
    expect(r.out).toContain("--url");
    expect(sClients(r)).toEqual([]);
    nothingChanged(e, r);
  });

  it("stops before any pveum write when the url does not verify against the CA", () => {
    // A custom certificate the system bundle does not verify: the run names
    // what is served and how to fix it.
    let e = custom(acmeCert());
    let r = run(e, BASE, {
      STUB_TLS_CA: path.join(e.root, "private-ca.pem"),
      STUB_TLS_NAMES: "pve1.example.org",
      STUB_TLS_CERT: acmeCert(),
    });
    expect(r.status).toBe(1);
    expect(r.out).toContain(
      `https://pve1.example.org:8006 does not verify against ${e.systemCa}: verify return code 20 (unable to get local issuer certificate)`,
    );
    // openssl 3.0 prints "CN = name", 3.2 and later "CN=name".
    expect(r.out).toMatch(/subject=CN ?= ?www\.example\.org/);
    expect(r.out).toMatch(/issuer=CN ?= ?www\.example\.org/);
    expect(r.out).toContain("--ca");
    nothingChanged(e, r);

    // The generated certificate, but what pveproxy serves lacks localhost.
    e = fresh();
    r = run(e, BASE, { STUB_TLS_NAMES: "pve1.example.org" });
    expect(r.status).toBe(1);
    expect(r.out).toContain(
      `https://localhost:8006 does not verify against ${e.pveCa}: verify return code 62 (hostname mismatch)`,
    );
    expect(r.out).toContain("--url");
    nothingChanged(e, r);

    // Nothing answers.
    e = fresh();
    r = run(e, BASE, { STUB_TLS_DOWN: "1" });
    expect(r.status).toBe(1);
    expect(r.out).toContain("could not connect to localhost:8006");
    nothingChanged(e, r);

    // --dry-run runs the same check and stops the same way.
    e = fresh();
    r = run(e, [...BASE, "--dry-run"], { STUB_TLS_NAMES: "pve1.example.org" });
    expect(r.status).toBe(1);
    expect(r.out).toContain("does not verify");
    nothingChanged(e, r);
  });

  it("--url and --ca win in either certificate case", () => {
    // A custom certificate from a private CA, called by another name and port.
    let e = custom(acmeCert());
    const privateCa = path.join(e.root, "private-ca.pem");
    fs.writeFileSync(
      privateCa,
      "-----BEGIN CERTIFICATE-----\nMIIBprivate\n-----END CERTIFICATE-----\n",
    );
    let r = run(e, [...BASE, "--url", "pve.example.org:8443", "--ca", privateCa], {
      STUB_TLS_CA: privateCa,
      STUB_TLS_NAMES: "pve.example.org",
      STUB_TLS_PORT: "8443",
      STUB_TLS_CERT: acmeCert(),
    });
    expect(r.out).toContain("Done.");
    expect(r.status).toBe(0);
    expect(sClients(r)).toEqual([
      `-connect pve.example.org:8443 -CAfile ${privateCa} -verify_hostname pve.example.org -verify_return_error`,
    ]);
    expect(readIni(e.ini)["/settings/proxmox"]).toMatchObject({
      url: "pve.example.org:8443",
      ca: privateCa,
    });
    expect(fs.existsSync(path.join(e.conf, "pve-root-ca.pem"))).toBe(false);

    // The generated certificate, called by an address it carries: the
    // cluster CA is still copied, and an address is verified as one.
    e = fresh();
    r = run(e, [...BASE, "--url", "https://127.0.0.1/api2/json"], { STUB_TLS_NAMES: "127.0.0.1" });
    expect(r.out).toContain("Done.");
    expect(r.status).toBe(0);
    expect(sClients(r)).toEqual([
      `-connect 127.0.0.1:8006 -CAfile ${e.pveCa} -verify_ip 127.0.0.1 -verify_return_error`,
    ]);
    expect(readIni(e.ini)["/settings/proxmox"]).toMatchObject({
      url: "https://127.0.0.1/api2/json",
      ca: path.join(e.conf, "pve-root-ca.pem"),
    });

    // A url the agent would refuse, or a relative --ca, is refused before
    // anything is asked.
    for (const args of [
      ["--url", "http://localhost:8006"],
      ["--url", "https://user@localhost"],
      ["--url", "https://a:8006,https://b:8006"],
      ["--url", "https://localhost:0"],
      ["--url", "https://localhost:x"],
      ["--url", "https://"],
      ["--ca", "relative.pem"],
    ]) {
      r = run(fresh(), [...BASE, ...args]);
      expect(r.status).toBe(1);
      expect(r.calls).toEqual([]);
    }
  });

  it("stops, changing nothing, without openssl", () => {
    // A PATH with every tool but openssl.
    const e = fresh(["openssl"]);
    const sys = path.join(e.root, "sysbin");
    fs.mkdirSync(sys);
    const linked = new Set<string>(["openssl"]);
    for (const dir of ["/usr/bin", "/bin"]) {
      for (const name of fs.readdirSync(dir)) {
        if (linked.has(name)) continue;
        linked.add(name);
        fs.symlinkSync(path.join(dir, name), path.join(sys, name));
      }
    }
    const r = run(e, BASE, { PATH: `${e.bin}:${sys}` });
    expect(r.status).toBe(1);
    expect(r.out).toContain("openssl not found");
    expect(r.calls).toEqual([]);
    nothingChanged(e, r);
  });

  it("refuses to run unless it is root on a PVE node with NSClient++ installed", () => {
    const cases: [string[], Record<string, string>, string][] = [
      [[], { STUB_UID: "1000" }, "must be run as root"],
      [["pveum"], {}, "pveum not found"],
      [["nscp"], {}, "nscp not found"],
      [[], { STUB_NO_ACCOUNT: "1" }, "no 'nsclient' account"],
    ];
    for (const [omit, extra, message] of cases) {
      const r = run(fresh(omit), BASE, extra);
      expect(r.status).toBe(1);
      expect(r.out).toContain(message);
      expect(r.calls).toEqual([]);
    }
  });

  it("rejects a token id the agent could not use, and options it does not have", () => {
    const e = fresh();
    for (const args of [
      ["--user", "nscp"],
      ["--user", "a=b@pve"],
      ["--token", "1abc"],
      ["--token", "mon!x"],
      // Options the helper does not have: undoing and replacing are manual.
      ["--rotate"],
      ["--remove"],
    ]) {
      const r = run(e, args);
      expect(r.status).toBe(1);
      expect(r.calls).toEqual([]);
    }
  });
});
