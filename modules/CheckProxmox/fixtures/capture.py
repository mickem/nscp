#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2004-2026 Michael Medin
# SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only
"""
Capture what a real Proxmox VE API answers to every request CheckProxmox
makes, and check it against the fields the module reads.

    python3 capture.py [--out DIR] [--no-redact]
    python3 capture.py --self-check

It takes the same environment variables as tests/checkproxmox-live.test.ts
(the header of that file is the how-to for the token, the CA and the
on-node checklist):

    NSCP_PROXMOX_URL           https://pve1.lab.example:8006 (the first of a
                               comma-separated list is used)
    NSCP_PROXMOX_TOKEN_ID      user@realm!tokenid
    NSCP_PROXMOX_TOKEN_FILE    a file holding the secret, or
    NSCP_PROXMOX_TOKEN_SECRET  the secret itself
    NSCP_PROXMOX_CA            optional: the cluster CA (pve-root-ca.pem)
    NSCP_PROXMOX_VERIFY        optional: `none` to skip certificate checks

and writes into DIR (default: ./pve-capture):

    version.json, cluster-status.json, resources-vm.json,
    resources-node.json, resources-storage.json, access-permissions.json
                        each answer as it came, {"data": ...} envelope included
    wrong-token.json    the status line and body of GET /version with a wrong
                        secret: the wording the module's 401 message quotes
    tls.json            the server certificate's subject, issuer and
                        subjectAltNames, and whether they cover `localhost`
                        (the module's default url) and the url's host
    report.txt          what is printed: per request the status line, the
                        fields the module reads that are absent from the
                        answer, the JSON types each field came in, the extra
                        fields, and the privileges the token holds

--redact is the default: node, guest, storage, pool, tag and cluster names,
addresses, VMIDs and ids are replaced with stable placeholders (the same
name gets the same placeholder in every file), keys and value types are
kept, so the directory can be sent back or committed as canned payloads.
The token id is replaced in every mode, and the secret is never written
or printed. --no-redact keeps the names, for your own debugging.

The fields the module reads are listed once, in READS below, and must match
pve_model.hpp: --self-check compares the two (no network) and fails when a
parser reads a field READS does not list, or the other way round.

The certificate is read in a handshake of its own that sends nothing, so
the token never goes to a server before its certificate is checked.

Python 3.8+ standard library only. Exit status: 0 everything answered and
nothing the module reads is missing, 1 a request failed or a field is
missing, 2 the configuration or the connection is wrong.
"""

import argparse
import datetime
import http.client
import ipaddress
import json
import os
import re
import socket
import ssl
import subprocess
import sys
import tempfile
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
MODEL = os.path.join(HERE, os.pardir, "pve_model.hpp")

# --- what the module reads ---------------------------------------------------
#
# Per request: the parser in pve_model.hpp that reads the answer, and per kind
# of entry (the entry's `type`; "*" for the single /version object) the
# fields it reads. A field in `optional` is absent by design when it has no
# value (an unlocked guest has no `lock`), so its absence is not a finding.

READS = {
    "/version": {
        "parser": "parse_version",
        "kinds": {"*": ["version", "release", "repoid"]},
        "optional": [],
    },
    "/cluster/status": {
        "parser": "parse_cluster_status",
        "kinds": {
            # absent on a standalone node
            "cluster": ["type", "name", "quorate", "version", "nodes"],
            "node": ["type", "name", "ip", "nodeid", "local", "online"],
        },
        # A standalone node may leave `online` out; the module then counts
        # the local node as online (has_key in parse_cluster_status).
        "optional": ["online"],
    },
    "/cluster/resources?type=vm": {
        "parser": "parse_guest",
        "kinds": {
            kind: [
                "type", "id", "vmid", "name", "node", "status", "lock", "hastate",
                "tags", "pool", "template", "cpu", "maxcpu", "mem", "maxmem",
                "disk", "maxdisk", "uptime",
            ]
            for kind in ("qemu", "lxc")
        },
        # Only present when set; usage fields are absent on an offline node.
        "optional": ["lock", "hastate", "tags", "pool", "name"],
    },
    "/cluster/resources?type=node": {
        "parser": "parse_nodes",
        "kinds": {
            "node": ["type", "node", "status", "maxcpu", "cpu", "mem", "maxmem",
                     "disk", "maxdisk", "uptime"],
        },
        "optional": [],
    },
    "/cluster/resources?type=storage": {
        "parser": "parse_storages",
        "kinds": {
            "storage": ["type", "storage", "node", "plugintype", "content",
                        "status", "shared", "disk", "maxdisk"],
        },
        "optional": [],
    },
}

# Not read by the module: what the token may do, to check against the
# privileges the module needs (from the PVE documentation, not verified).
PERMISSIONS = "/access/permissions"
NEEDED_PRIVILEGES = {
    "Sys.Audit": "/cluster/status and the node entries of /cluster/resources",
    "VM.Audit": "the guests in /cluster/resources (each guest is filtered by it)",
    "Datastore.Audit": "the storage in /cluster/resources (each storage is filtered by it)",
}

FILES = {
    "/version": "version.json",
    "/cluster/status": "cluster-status.json",
    "/cluster/resources?type=vm": "resources-vm.json",
    "/cluster/resources?type=node": "resources-node.json",
    "/cluster/resources?type=storage": "resources-storage.json",
    PERMISSIONS: "access-permissions.json",
}

# Fields whose distinct values are worth seeing (they are matched on).
ENUMS = ["status", "hastate", "lock", "plugintype", "type", "level"]

WRONG_SECRET = "00000000-0000-0000-0000-000000000000"


# --- the self-check against pve_model.hpp --------------------------------------

READ_CALL = re.compile(r'\b(?:get_str|get_num|get_flag|get_double|get_int_or_string|has_key)\(\s*o\s*,\s*"([^"]+)"')


def parser_bodies(source):
    """{function name: body} for every `inline bool parse_...(` in the header."""
    out = {}
    for m in re.finditer(r"inline bool (parse_\w+)\(", source):
        start = source.index("{", m.end())
        depth = 0
        for i in range(start, len(source)):
            if source[i] == "{":
                depth += 1
            elif source[i] == "}":
                depth -= 1
                if depth == 0:
                    out[m.group(1)] = source[start:i]
                    break
    return out


def self_check():
    with open(MODEL, encoding="utf-8") as f:
        bodies = parser_bodies(f.read())
    ok = True
    for path, spec in READS.items():
        body = bodies.get(spec["parser"])
        if body is None:
            print(f"{path}: pve_model.hpp has no {spec['parser']}()")
            ok = False
            continue
        in_code = set(READ_CALL.findall(body))
        listed = set(k for keys in spec["kinds"].values() for k in keys)
        if in_code - listed:
            print(f"{path}: {spec['parser']}() reads {sorted(in_code - listed)}, not in READS")
            ok = False
        if listed - in_code:
            print(f"{path}: READS lists {sorted(listed - in_code)}, which {spec['parser']}() does not read")
            ok = False
    print("READS matches pve_model.hpp" if ok else "READS and pve_model.hpp disagree")
    return 0 if ok else 1


# --- redaction -----------------------------------------------------------------

class Redactor:
    """Stable placeholders: the same real value always gets the same one."""

    PREFIX = {"node": "node", "guest": "guest", "storage": "storage", "pool": "pool",
              "tag": "tag", "cluster": "cluster", "item": "item"}

    def __init__(self, enabled, token_id):
        self.enabled = enabled
        self.token_id = token_id
        self.maps = {}   # category -> {real: placeholder}
        self.known = {}  # real string -> placeholder, for the final sweep

    def _map(self, category, value, make):
        table = self.maps.setdefault(category, {})
        if value not in table:
            table[value] = make(len(table) + 1)
            # VMIDs stay out of the sweep: "100" would match too much.
            if isinstance(value, str) and category != "vmid":
                self.known.setdefault(value, table[value])
        return table[value]

    def name(self, category, value):
        if not self.enabled or not isinstance(value, str) or value == "":
            return value
        return self._map(category, value, lambda n: f"{self.PREFIX[category]}{n}")

    def ip(self, value):
        if not self.enabled or not isinstance(value, str) or value == "":
            return value
        try:
            addr = ipaddress.ip_address(value)
        except ValueError:
            return self.name("item", value)
        if addr.is_loopback:
            return value
        if addr.version == 6:
            return self._map("ip", value, lambda n: f"2001:db8::{n:x}")
        return self._map("ip", value, lambda n: f"192.0.2.{n}")

    def vmid(self, value):
        """A VMID keeps its JSON type: an int stays an int, a string a string."""
        if not self.enabled:
            return value
        key = str(value)
        mapped = self._map("vmid", key, lambda n: str(1000 + n))
        return int(mapped) if isinstance(value, int) and not isinstance(value, bool) else mapped

    def tags(self, value):
        if not self.enabled or not isinstance(value, str) or value == "":
            return value
        parts = re.split(r"([;, ])", value)
        return "".join(p if p in (";", ",", " ", "") else self.name("tag", p) for p in parts)

    def resource_id(self, value):
        """qemu/100, lxc/200, node/<n>, storage/<n>/<s>, pool/<p>, sdn/<n>/<z>."""
        if not self.enabled or not isinstance(value, str) or "/" not in value:
            return value
        parts = value.split("/")
        kind = parts[0]
        if kind in ("qemu", "lxc") and len(parts) == 2:
            return f"{kind}/{self.vmid(parts[1])}"
        if kind == "node" and len(parts) == 2:
            return f"node/{self.name('node', parts[1])}"
        if kind == "storage" and len(parts) == 3:
            return f"storage/{self.name('node', parts[1])}/{self.name('storage', parts[2])}"
        if kind == "pool" and len(parts) == 2:
            return f"pool/{self.name('pool', parts[1])}"
        if kind == "sdn" and len(parts) == 3:
            return f"sdn/{self.name('node', parts[1])}/{self.name('item', parts[2])}"
        return "/".join([kind] + [self.name("item", p) for p in parts[1:]])

    def acl_path(self, path):
        """/vms/<vmid>, /nodes/<n>, /storage/<s>, /pool/<p>; deeper parts generic."""
        if not self.enabled:
            return path
        parts = path.split("/")
        if len(parts) < 3 or parts[2] == "":
            return path
        top = parts[1]
        if top == "vms":
            parts[2] = str(self.vmid(parts[2]))
        elif top == "nodes":
            parts[2] = self.name("node", parts[2])
        elif top == "storage":
            parts[2] = self.name("storage", parts[2])
        elif top == "pool":
            parts[2] = self.name("pool", parts[2])
        else:
            parts[2] = self.name("item", parts[2])
        parts[3:] = [self.name("item", p) if p else p for p in parts[3:]]
        return "/".join(parts)

    def entry(self, e):
        """One object of /cluster/status or /cluster/resources."""
        if not self.enabled or not isinstance(e, dict):
            return e
        kind = e.get("type")
        out = {}
        for k, v in e.items():
            if k == "node":
                out[k] = self.name("node", v)
            elif k == "name":
                category = {"node": "node", "cluster": "cluster"}.get(kind, "guest")
                out[k] = self.name(category, v)
            elif k == "storage":
                out[k] = self.name("storage", v)
            elif k == "pool":
                out[k] = self.name("pool", v)
            elif k == "tags":
                out[k] = self.tags(v)
            elif k == "ip":
                out[k] = self.ip(v)
            elif k == "vmid":
                out[k] = self.vmid(v)
            elif k == "id":
                out[k] = self.resource_id(v)
            elif k in ("sdn", "zone"):
                out[k] = self.name("item", v)
            else:
                out[k] = v
        return out

    def answer(self, path, body):
        """A whole parsed answer ({"data": ...})."""
        if not isinstance(body, dict):
            return body
        data = body.get("data")
        if path == PERMISSIONS and isinstance(data, dict):
            data = {self.acl_path(p): privs for p, privs in data.items()}
        elif isinstance(data, list):
            data = [self.entry(e) for e in data]
        return {**body, "data": self.sweep(data)}

    def sweep(self, value):
        """Any string equal to a name already replaced, wherever it sits."""
        if not self.enabled:
            return value
        if isinstance(value, dict):
            return {k: self.sweep(v) for k, v in value.items()}
        if isinstance(value, list):
            return [self.sweep(v) for v in value]
        if isinstance(value, str) and value in self.known:
            return self.known[value]
        return value

    def text(self, s, secret):
        """Free text (an error body): the secret and token id always go."""
        if secret:
            s = s.replace(secret, "<secret>")
        if self.token_id:
            s = s.replace(self.token_id, "<token id>")
        return s

    def leaks(self, doc):
        """Real names (3+ characters) still present in a redacted document:
        in a string value or an ACL path, as a whole name (so `local` is not
        found in `localhost`, nor in the field called `local`)."""
        if not self.enabled:
            return []
        texts = []

        def walk(v):
            if isinstance(v, dict):
                for k, x in v.items():
                    if k.startswith("/"):
                        texts.append(k)
                    walk(x)
            elif isinstance(v, list):
                for x in v:
                    walk(x)
            elif isinstance(v, str):
                texts.append(v)

        walk(doc)
        found = set()
        for real, ph in self.known.items():
            if len(real) < 3 or real.isdigit():
                continue
            pattern = re.compile(r"(?<![\w-])" + re.escape(real) + r"(?![\w-])")
            if any(pattern.search(t) for t in texts):
                found.add(ph)
        return sorted(found)

    def host(self, value):
        """A host name: localhost stays, a node's short name and FQDN map to
        its node placeholder (pve-ssl.pem names the node both ways)."""
        if not self.enabled or not isinstance(value, str) or value in ("", "localhost"):
            return value
        try:
            ipaddress.ip_address(value)
            return self.ip(value)
        except ValueError:
            pass
        short = value.split(".")[0]
        return self.name("node", short) + (".<domain>" if "." in value else "")


# --- HTTP and TLS --------------------------------------------------------------

def base_context(ca=None):
    """A client context that refuses anything older than TLS 1.2, which is
    also the module's own floor (`tls version = tlsv1.2+`): an old Python's
    default context still allows TLS 1.0 and 1.1."""
    ctx = ssl.create_default_context(cafile=ca or None)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    return ctx


def tls_context(verify, ca):
    if verify == "none":
        ctx = base_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        return ctx
    return base_context(ca)


def decode_der(der):
    """The decoded certificate, as ssl.getpeercert() would give it verified."""
    pem = ssl.DER_cert_to_PEM_cert(der)
    fd, path = tempfile.mkstemp(suffix=".pem")
    try:
        with os.fdopen(fd, "w") as f:
            f.write(pem)
        try:
            return ssl._ssl._test_decode_cert(path)  # CPython; stable since 3.x
        except Exception:
            out = subprocess.run(["openssl", "x509", "-in", path, "-noout", "-subject", "-issuer",
                                  "-ext", "subjectAltName"], capture_output=True, text=True)
            return {"openssl": out.stdout}
    finally:
        os.unlink(path)


def name_matches(pattern, host):
    pattern, host = pattern.lower(), host.lower()
    if pattern.startswith("*."):
        return "." in host and host.split(".", 1)[1] == pattern[2:]
    return pattern == host


def covers(sans, host):
    try:
        addr = ipaddress.ip_address(host)
        return any(t == "IP Address" and ipaddress.ip_address(v.strip()) == addr for t, v in sans)
    except ValueError:
        return any(t == "DNS" and name_matches(v, host) for t, v in sans)


def certificate(host, port, verify, ca, redactor):
    """Handshake twice, sending nothing: once to read the certificate whatever
    it is, once the way the requests will verify it."""
    info = {}
    raw = base_context()
    raw.check_hostname = False
    raw.verify_mode = ssl.CERT_NONE
    with socket.create_connection((host, port), timeout=15) as s:
        with raw.wrap_socket(s, server_hostname=host) as t:
            der = t.getpeercert(binary_form=True)
            info["tls_version"] = t.version()
    cert = decode_der(der)
    sans = [tuple(x) for x in cert.get("subjectAltName", ())]
    info["covers_localhost"] = covers(sans, "localhost")
    info["covers_127.0.0.1"] = covers(sans, "127.0.0.1")
    info["covers_url_host"] = covers(sans, host)

    def attribute(k, v):
        # The CA is "CN=Proxmox Virtual Environment, OU=<cluster uuid>, O=PVE
        # Cluster Manager CA"; a node certificate's CN is the node's FQDN.
        if k == "organizationalUnitName":
            return redactor.name("item", v)
        if k == "commonName" and " " not in v:
            return redactor.host(v)
        return v

    def rdn(name):
        return [[(k, attribute(k, v)) for k, v in part] for part in name]

    def san(t, v):
        return [t, redactor.ip(v.strip()) if t == "IP Address" else redactor.host(v)]

    info["subject"] = rdn(cert.get("subject", ())) if "subject" in cert else cert.get("openssl")
    info["issuer"] = rdn(cert.get("issuer", ())) if "issuer" in cert else None
    info["subjectAltName"] = [san(t, v) for t, v in sans]
    info["notAfter"] = cert.get("notAfter")
    try:
        with socket.create_connection((host, port), timeout=15) as s:
            with tls_context(verify, ca).wrap_socket(s, server_hostname=host):
                info["verified"] = "skipped (NSCP_PROXMOX_VERIFY=none)" if verify == "none" else "ok"
    except ssl.SSLError as e:
        info["verified"] = f"FAILED: {e}"
    return info


def get(host, port, base, api_path, authorization, ctx):
    """(status, reason, body text) of GET <base>/api2/json<api_path>."""
    conn = http.client.HTTPSConnection(host, port, context=ctx, timeout=30)
    try:
        conn.request("GET", base + "/api2/json" + api_path,
                     headers={"Authorization": authorization, "Accept": "application/json",
                              "User-Agent": "NSClient++ CheckProxmox capture"})
        r = conn.getresponse()
        return r.status, r.reason, r.read().decode("utf-8", "replace")
    finally:
        conn.close()


# --- the checks on an answer ---------------------------------------------------

def json_type(v):
    if isinstance(v, bool):
        return "bool"
    if isinstance(v, int):
        return "int"
    if isinstance(v, float):
        return "float"
    if isinstance(v, str):
        return "string"
    if v is None:
        return "null"
    return type(v).__name__


def examine(path, data, lines):
    """Report what the module reads against what came back. True when nothing
    the module needs is missing."""
    spec = READS[path]
    entries = [data] if isinstance(data, dict) else [e for e in data if isinstance(e, dict)]
    by_kind = {}
    for e in entries:
        kind = "*" if "*" in spec["kinds"] else e.get("type", "?")
        by_kind.setdefault(kind, []).append(e)
    ok = True
    for kind, expected in spec["kinds"].items():
        rows = by_kind.get(kind, [])
        label = "the answer" if kind == "*" else f"{len(rows)} '{kind}' entries"
        if not rows:
            note = " (a standalone node has none)" if kind == "cluster" else ""
            lines.append(f"  {label}{note}")
            continue
        lines.append(f"  {label}:")
        missing, partial, types = [], [], {}
        for key in expected:
            have = [e for e in rows if key in e]
            types[key] = sorted({json_type(e[key]) for e in have})
            if not have:
                missing.append(key)
            elif len(have) < len(rows):
                partial.append(f"{key} ({len(rows) - len(have)} of {len(rows)} lack it)")
        required_missing = [k for k in missing if k not in spec["optional"]]
        optional_missing = [k for k in missing if k in spec["optional"]]
        if required_missing:
            ok = False
            lines.append(f"    ABSENT (read by the module, in no entry): {', '.join(required_missing)}")
        if optional_missing:
            lines.append(f"    absent, optional (only present when set): {', '.join(optional_missing)}")
        if partial:
            lines.append(f"    in some entries only: {'; '.join(partial)}")
        if not required_missing and not optional_missing and not partial:
            lines.append("    every field the module reads is present in every entry")
        lines.append("    types: " + ", ".join(f"{k}={'|'.join(t) or '-'}" for k, t in types.items()))
        extra = sorted({k for e in rows for k in e} - set(expected))
        if extra:
            lines.append(f"    not read: {', '.join(extra)}")
        for key in ENUMS:
            values = sorted({str(e[key]) for e in rows
                             if key in e and isinstance(e[key], (str, int)) and e[key] != ""})
            if values and key != "type":
                lines.append(f"    {key} values: {', '.join(values)}")
    return ok


def privileges(data, lines):
    if not isinstance(data, dict):
        lines.append("  no permission map in the answer")
        return
    root = data.get("/", {})
    for priv, why in NEEDED_PRIVILEGES.items():
        where = [p for p, privs in data.items() if isinstance(privs, dict) and privs.get(priv)]
        state = "on /" if priv in root and root.get(priv) else (
            f"only on {len(where)} narrower path(s)" if where else "NOT GRANTED")
        lines.append(f"  {priv}: {state} - needed for {why}")


# --- main ------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", default="pve-capture", help="directory to write into (default: ./pve-capture)")
    parser.add_argument("--redact", dest="redact", action="store_true", default=True,
                        help="replace names, addresses and ids with placeholders (the default)")
    parser.add_argument("--no-redact", dest="redact", action="store_false",
                        help="keep names, addresses and ids (the secret is never written)")
    parser.add_argument("--self-check", action="store_true",
                        help="compare READS with pve_model.hpp and exit (no network)")
    args = parser.parse_args()
    if args.self_check:
        return self_check()

    url = os.environ.get("NSCP_PROXMOX_URL", "").split(",")[0].strip()
    token_id = os.environ.get("NSCP_PROXMOX_TOKEN_ID", "")
    token_file = os.environ.get("NSCP_PROXMOX_TOKEN_FILE", "")
    secret = os.environ.get("NSCP_PROXMOX_TOKEN_SECRET", "")
    ca = os.environ.get("NSCP_PROXMOX_CA", "")
    verify = os.environ.get("NSCP_PROXMOX_VERIFY", "peer")
    if token_file:
        try:
            with open(token_file, encoding="utf-8") as f:
                secret = f.read().strip()
        except OSError as e:
            print(f"Cannot read NSCP_PROXMOX_TOKEN_FILE: {e.strerror}", file=sys.stderr)
            return 2
    if not url or not token_id or not secret:
        print("Set NSCP_PROXMOX_URL, NSCP_PROXMOX_TOKEN_ID and NSCP_PROXMOX_TOKEN_FILE "
              "(or NSCP_PROXMOX_TOKEN_SECRET); see the docstring.", file=sys.stderr)
        return 2
    parsed = urllib.parse.urlsplit(url)
    if parsed.scheme != "https" or not parsed.hostname:
        print("NSCP_PROXMOX_URL must be https://host[:port]", file=sys.stderr)
        return 2
    host, port, base = parsed.hostname, parsed.port or 8006, parsed.path.rstrip("/")
    os.makedirs(args.out, exist_ok=True)
    red = Redactor(args.redact, token_id)
    shown_url = "https://<host>:%d%s" % (port, base) if args.redact else f"https://{host}:{port}{base}"

    lines = [f"CheckProxmox capture of {shown_url} at {datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds')}",
             f"redacted: {'yes' if args.redact else 'NO'}; verify: {verify}; ca: {'set' if ca else 'system store'}", ""]

    def write(name, doc):
        """Write `doc`; return the real names it may still hold."""
        text = json.dumps(doc, indent=1, ensure_ascii=False) + "\n"
        text = red.text(text, secret)
        with open(os.path.join(args.out, name), "w", encoding="utf-8") as f:
            f.write(text)
        return red.leaks(doc)

    # 1. The certificate, before any request carries the token.
    lines.append("TLS certificate:")
    try:
        tls = certificate(host, port, verify, ca, red)
    except (OSError, ssl.SSLError) as e:
        print(f"Cannot connect to {shown_url}: {e}", file=sys.stderr)
        return 2
    lines.append(f"  verified: {tls['verified']}")
    lines.append(f"  subjectAltName: {', '.join(f'{t}:{v}' for t, v in tls['subjectAltName']) or '(none)'}")
    lines.append(f"  covers localhost: {'yes' if tls['covers_localhost'] else 'no'}; "
                 f"covers 127.0.0.1: {'yes' if tls['covers_127.0.0.1'] else 'no'}; "
                 f"covers the url's host: {'yes' if tls['covers_url_host'] else 'no'}")
    lines.append("")
    write("tls.json", tls)
    if verify != "none" and tls["verified"] != "ok":
        lines.append("Not sending the token to a server whose certificate did not verify: set NSCP_PROXMOX_CA "
                     "to the cluster CA (/etc/pve/pve-root-ca.pem), or NSCP_PROXMOX_VERIFY=none in a lab.")
        print("\n".join(lines))
        with open(os.path.join(args.out, "report.txt"), "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
        return 2

    ctx = tls_context(verify, ca)
    authorization = f"PVEAPIToken={token_id}={secret}"
    status_ok = fields_ok = True
    leaks = set()
    for path in list(READS) + [PERMISSIONS]:
        try:
            status, reason, text = get(host, port, base, path, authorization, ctx)
        except (OSError, ssl.SSLError, http.client.HTTPException) as e:
            lines.append(f"GET {path}: failed: {red.text(str(e), secret)}")
            status_ok = False
            continue
        lines.append(f"GET {path}: HTTP {status} {reason}")
        try:
            body = json.loads(text)
        except ValueError:
            body = None
        if status != 200 or not isinstance(body, dict):
            status_ok = False
            write(FILES[path], {"status": status, "reason": reason, "body": red.text(text, secret)})
            lines.append(f"  body: {red.text(text, secret)[:300]}")
            continue
        data = body.get("data")
        if path == PERMISSIONS:
            privileges(data, lines)
        elif not examine(path, data, lines):
            fields_ok = False
        leaks.update(write(FILES[path], red.answer(path, body)))
    lines.append("")

    # 2. A wrong secret, for the wording of the 401 the module quotes.
    status, reason, text = get(host, port, base, "/version", f"PVEAPIToken={token_id}={WRONG_SECRET}", ctx)
    write("wrong-token.json", {"request": "GET /version with a wrong secret", "status": status,
                               "reason": reason, "body": red.text(text, secret)})
    lines.append(f"Wrong secret: HTTP {status} {reason}; body: {red.text(text, secret)[:200]}")
    if status != 401:
        lines.append("  expected 401: the module's 'rejected the API token' message is only given for 401")
    lines.append("")

    # Names learnt from the answers may also be in the certificate.
    leaks.update(red.leaks(tls))
    if leaks:
        lines.append("Possible leaks: a real name still appears in a redacted file (shown by its placeholder): "
                     + ", ".join(sorted(leaks)) + ". Check before sending the files on.")
    lines.append(f"Written to {os.path.abspath(args.out)}")
    print("\n".join(lines))
    with open(os.path.join(args.out, "report.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    return 0 if status_ok and fields_ok else 1


if __name__ == "__main__":
    sys.exit(main())
