"""Create, sign and verify the release manifest `nscp update` trusts.

A release carries ``NSCP-<version>-manifest.json`` - the SHA-256 and size of
every package - and ``NSCP-<version>-manifest.json.sig``, an Ed25519 signature
over it. The agent verifies the signature against the release public key
compiled into it (``libs/update/release_keys.cpp``) and the package it
downloads against the manifest; see ``include/update/update.hpp`` for the
reader and the trust model.

What is signed is not the bare file but ``nsclient-release/manifest/v1``, a
NUL byte, then the file - so a signature made with the release key for
anything else can never pass as a manifest. ``SIGNING_DOMAIN`` here and
``kManifestDomain`` in ``libs/update/update.cpp`` must stay the same string.

Stdlib only, plus the ``openssl`` command line for Ed25519 (3.0 or later, for
``pkeyutl -rawin``): it runs on the bare hosted runners.

Usage::

    release_manifest.py create --version 0.31.0 --output NSCP-0.31.0-manifest.json NSCP-0.31.0-*.msi ...
    RELEASE_MANIFEST_KEY="$(cat key.pem)" release_manifest.py sign NSCP-0.31.0-manifest.json
    release_manifest.py verify --public-key pub.pem NSCP-0.31.0-manifest.json
    release_manifest.py verify --keys-from libs/update/release_keys.cpp NSCP-0.31.0-manifest.json
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

SIGNING_DOMAIN = b"nsclient-release/manifest/v1"
SCHEMA = 1
PRODUCT = "nsclient++"
CHUNK = 1 << 20

# What the agent accepts as an asset name (is_safe_file_name in update.cpp).
_SAFE_NAME = re.compile(r"^[A-Za-z0-9_+][A-Za-z0-9._+-]{0,127}$")
_VERSION = re.compile(r"^\d{1,6}(\.\d{1,6}){0,3}$")
_PEM_PUBLIC_KEY = re.compile(r"-----BEGIN PUBLIC KEY-----.*?-----END PUBLIC KEY-----", re.S)


class ManifestError(Exception):
    pass


def signing_bytes(manifest: bytes) -> bytes:
    return SIGNING_DOMAIN + b"\0" + manifest


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(CHUNK), b""):
            h.update(chunk)
    return h.hexdigest()


def create(version: str, files: list[Path]) -> bytes:
    """The manifest for `files`, as the bytes to publish and sign."""
    if not _VERSION.match(version):
        raise ManifestError(f"'{version}' is not a release version")
    if not files:
        raise ManifestError("no files to list")
    prefix = f"NSCP-{version}-"
    assets = []
    seen = set()
    for path in sorted(files, key=lambda p: p.name):
        name = path.name
        if not _SAFE_NAME.match(name) or ".." in name:
            raise ManifestError(f"'{name}' is not a name the agent accepts")
        if not name.startswith(prefix):
            raise ManifestError(f"'{name}' is not a package of {version} (expected {prefix}...)")
        if name in seen:
            raise ManifestError(f"'{name}' is listed twice")
        seen.add(name)
        size = path.stat().st_size
        if size <= 0:
            raise ManifestError(f"'{name}' is empty")
        assets.append({"name": name, "sha256": _sha256_file(path), "size": size})
    document = {"schema": SCHEMA, "product": PRODUCT, "version": version, "assets": assets}
    return (json.dumps(document, indent=2) + "\n").encode("utf-8")


def _openssl(args: list[str]) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(["openssl", *args], capture_output=True)
    except FileNotFoundError as e:
        raise ManifestError("the openssl command line tool is needed to sign and verify") from e


def _openssl_version_hint() -> str:
    """Why a signing failure is most likely the tool, when it is too old.

    Ed25519 signs the message itself, which `pkeyutl` only does with -rawin,
    and that arrived in OpenSSL 3.0. An older openssl, or LibreSSL under the
    same name, fails on the option.
    """
    try:
        version = _openssl(["version"]).stdout.decode(errors="replace").strip()
    except ManifestError:
        return ""
    match = re.match(r"OpenSSL (\d+)\.", version)
    if match and int(match.group(1)) >= 3:
        return ""
    return f" (this needs OpenSSL 3.0 or later; the openssl found is '{version}')"


def sign(manifest: bytes, private_key_pem: str) -> str:
    """Base64 Ed25519 signature over the domain-prefixed manifest."""
    with tempfile.TemporaryDirectory(prefix="release-manifest-") as tmp:
        key = Path(tmp) / "key.pem"
        # Created owner-only before the key is written into it.
        fd = os.open(key, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w") as f:
            f.write(private_key_pem.strip() + "\n")
        message = Path(tmp) / "message"
        message.write_bytes(signing_bytes(manifest))
        result = _openssl(["pkeyutl", "-sign", "-inkey", str(key), "-rawin", "-in", str(message)])
        if result.returncode != 0:
            raise ManifestError(
                "openssl could not sign: "
                + result.stderr.decode(errors="replace").strip()
                + _openssl_version_hint()
            )
        if len(result.stdout) != 64:
            raise ManifestError("the key is not an Ed25519 key (the signature is not 64 bytes)")
        return base64.b64encode(result.stdout).decode("ascii")


def public_key_of(private_key_pem: str) -> str:
    with tempfile.TemporaryDirectory(prefix="release-manifest-") as tmp:
        key = Path(tmp) / "key.pem"
        fd = os.open(key, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w") as f:
            f.write(private_key_pem.strip() + "\n")
        result = _openssl(["pkey", "-in", str(key), "-pubout"])
        if result.returncode != 0:
            raise ManifestError("openssl could not read the key: " + result.stderr.decode(errors="replace").strip())
        return result.stdout.decode("ascii")


def verify(manifest: bytes, signature_b64: str, public_keys_pem: list[str]) -> bool:
    """Whether any of the keys made the signature."""
    try:
        signature = base64.b64decode(signature_b64.strip(), validate=True)
    except ValueError:
        return False
    with tempfile.TemporaryDirectory(prefix="release-manifest-") as tmp:
        message = Path(tmp) / "message"
        message.write_bytes(signing_bytes(manifest))
        sigfile = Path(tmp) / "signature"
        sigfile.write_bytes(signature)
        for index, pem in enumerate(public_keys_pem):
            key = Path(tmp) / f"pub{index}.pem"
            key.write_text(pem.strip() + "\n")
            result = _openssl(
                ["pkeyutl", "-verify", "-pubin", "-inkey", str(key), "-rawin", "-in", str(message), "-sigfile", str(sigfile)]
            )
            if result.returncode == 0:
                return True
    return False


def keys_from_source(source: str) -> list[str]:
    """The PEM public keys in the agent's release_keys.cpp.

    They are C++ string literals there, one line of the PEM per literal, so
    the quotes and escaped newlines are folded away first. Comment lines are
    dropped: the file's example key lives in one.
    """
    code = "\n".join(line for line in source.splitlines() if not line.lstrip().startswith("//"))
    text = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', code)).replace("\\n", "\n")
    return _PEM_PUBLIC_KEY.findall(text)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command", required=True)

    p_create = sub.add_parser("create", help="write the manifest for a set of release files")
    p_create.add_argument("--version", required=True)
    p_create.add_argument("--output", required=True, type=Path)
    p_create.add_argument("files", nargs="+", type=Path)

    p_sign = sub.add_parser("sign", help="write <manifest>.sig")
    p_sign.add_argument("--key-env", default="RELEASE_MANIFEST_KEY", help="environment variable holding the PEM private key")
    p_sign.add_argument("manifest", type=Path)

    p_verify = sub.add_parser("verify", help="check <manifest>.sig")
    p_verify.add_argument("--public-key", action="append", type=Path, default=[], help="PEM public key file; repeatable")
    p_verify.add_argument("--keys-from", type=Path, help="C++ source holding the agent's compiled-in keys")
    p_verify.add_argument("--key-env", help="environment variable holding the PEM private key whose public half to check against")
    p_verify.add_argument("manifest", type=Path)

    args = parser.parse_args(argv)
    try:
        if args.command == "create":
            args.output.write_bytes(create(args.version, args.files))
            print(f"Wrote {args.output} ({len(args.files)} files)")
            return 0
        if args.command == "sign":
            key = os.environ.get(args.key_env, "")
            if not key.strip():
                raise ManifestError(f"${args.key_env} is empty: no key to sign with")
            signature = sign(args.manifest.read_bytes(), key)
            sig_path = args.manifest.with_name(args.manifest.name + ".sig")
            sig_path.write_text(signature + "\n")
            print(f"Wrote {sig_path}")
            return 0
        if args.command == "verify":
            keys = [p.read_text() for p in args.public_key]
            if args.keys_from:
                keys += keys_from_source(args.keys_from.read_text())
            if args.key_env:
                keys.append(public_key_of(os.environ.get(args.key_env, "")))
            if not keys:
                raise ManifestError("no public key to verify against")
            signature = args.manifest.with_name(args.manifest.name + ".sig").read_text()
            if not verify(args.manifest.read_bytes(), signature, keys):
                raise ManifestError(f"{args.manifest}.sig is not a signature by any of the {len(keys)} key(s)")
            print(f"{args.manifest}: signature ok")
            return 0
    except (ManifestError, OSError) as e:
        print(f"release_manifest: {e}", file=sys.stderr)
        return 1
    return 2


if __name__ == "__main__":
    sys.exit(main())
