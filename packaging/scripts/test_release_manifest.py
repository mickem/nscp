"""Unit tests for release_manifest.py.

Signing goes through the real ``openssl`` command line, so the sign/verify
cases are skipped where it is missing or too old for Ed25519 raw input.
"""

from __future__ import annotations

import base64
import hashlib
import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import release_manifest as rm


def _generate_key() -> str | None:
    if shutil.which("openssl") is None:
        return None
    result = subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519"], capture_output=True)
    return result.stdout.decode("ascii") if result.returncode == 0 else None


class CreateTests(unittest.TestCase):
    def setUp(self) -> None:
        self.dir = Path(tempfile.mkdtemp(prefix="rm-test-"))
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)

    def _file(self, name: str, content: bytes = b"package") -> Path:
        path = self.dir / name
        path.write_bytes(content)
        return path

    def test_lists_digest_and_size_sorted_by_name(self) -> None:
        b = self._file("NSCP-0.31.0-x64.msi", b"msi bytes")
        a = self._file("NSCP-0.31.0-debian-trixie-amd64.deb", b"deb")
        document = json.loads(rm.create("0.31.0", [b, a]))
        self.assertEqual(document["schema"], 1)
        self.assertEqual(document["product"], "nsclient++")
        self.assertEqual(document["version"], "0.31.0")
        self.assertEqual([x["name"] for x in document["assets"]], [a.name, b.name])
        self.assertEqual(document["assets"][1]["sha256"], hashlib.sha256(b"msi bytes").hexdigest())
        self.assertEqual(document["assets"][1]["size"], 9)

    def test_is_deterministic(self) -> None:
        files = [self._file("NSCP-0.31.0-x64.msi"), self._file("NSCP-0.31.0-Win32.msi")]
        self.assertEqual(rm.create("0.31.0", files), rm.create("0.31.0", list(reversed(files))))

    def test_refuses_what_the_agent_would_refuse(self) -> None:
        with self.assertRaises(rm.ManifestError):
            rm.create("latest", [self._file("NSCP-latest-x64.msi")])
        with self.assertRaises(rm.ManifestError):
            rm.create("0.31.0", [])
        with self.assertRaises(rm.ManifestError):  # another version's package
            rm.create("0.31.0", [self._file("NSCP-0.30.0-x64.msi")])
        with self.assertRaises(rm.ManifestError):  # a space in the name
            rm.create("0.31.0", [self._file("NSCP-0.31.0-x64 copy.msi")])
        with self.assertRaises(rm.ManifestError):
            rm.create("0.31.0", [self._file("NSCP-0.31.0-x64.msi", b"")])
        with self.assertRaises(rm.ManifestError):
            f = self._file("NSCP-0.31.0-x64.msi")
            rm.create("0.31.0", [f, f])


class KeysFromSourceTests(unittest.TestCase):
    PEM = "-----BEGIN PUBLIC KEY-----\nMCowBQYDK2VwAyEAabc\n-----END PUBLIC KEY-----"

    def test_reads_keys_out_of_cpp_string_literals(self) -> None:
        source = (
            "static const std::vector<std::string> keys = {\n"
            '      "-----BEGIN PUBLIC KEY-----\\n"\n'
            '      "MCowBQYDK2VwAyEAabc\\n"\n'
            '      "-----END PUBLIC KEY-----\\n",\n'
            "};\n"
        )
        self.assertEqual(rm.keys_from_source(source), [self.PEM])

    def test_ignores_the_commented_out_example(self) -> None:
        source = (
            "  static const std::vector<std::string> keys = {\n"
            '      // "-----BEGIN PUBLIC KEY-----\\n"\n'
            '      // "MCowBQYDK2VwAyEA...\\n"\n'
            '      // "-----END PUBLIC KEY-----\\n",\n'
            "  };\n"
        )
        self.assertEqual(rm.keys_from_source(source), [])

    def test_the_shipped_key_file_parses(self) -> None:
        source = (Path(__file__).resolve().parents[2] / "libs" / "update" / "release_keys.cpp").read_text()
        for pem in rm.keys_from_source(source):
            self.assertIn("BEGIN PUBLIC KEY", pem)


@unittest.skipIf(_generate_key() is None, "no openssl with Ed25519 support")
class SignTests(unittest.TestCase):
    MANIFEST = b'{"schema": 1}\n'

    def setUp(self) -> None:
        self.key = _generate_key()
        self.public = rm.public_key_of(self.key)

    def test_round_trip(self) -> None:
        signature = rm.sign(self.MANIFEST, self.key)
        self.assertEqual(len(base64.b64decode(signature)), 64)
        self.assertTrue(rm.verify(self.MANIFEST, signature + "\n", [self.public]))

    def test_a_changed_manifest_does_not_verify(self) -> None:
        signature = rm.sign(self.MANIFEST, self.key)
        self.assertFalse(rm.verify(self.MANIFEST + b" ", signature, [self.public]))

    def test_another_key_does_not_verify_but_any_listed_key_does(self) -> None:
        other = rm.public_key_of(_generate_key())
        signature = rm.sign(self.MANIFEST, self.key)
        self.assertFalse(rm.verify(self.MANIFEST, signature, [other]))
        self.assertTrue(rm.verify(self.MANIFEST, signature, [other, self.public]))

    def test_the_signature_covers_the_domain_prefix(self) -> None:
        # What signing the bare file would give - i.e. any other use of the key.
        with tempfile.TemporaryDirectory() as tmp:
            key = Path(tmp) / "k.pem"
            key.write_text(self.key)
            message = Path(tmp) / "m"
            message.write_bytes(self.MANIFEST)
            bare = subprocess.run(
                ["openssl", "pkeyutl", "-sign", "-inkey", str(key), "-rawin", "-in", str(message)], capture_output=True
            ).stdout
        self.assertFalse(rm.verify(self.MANIFEST, base64.b64encode(bare).decode(), [self.public]))
        self.assertEqual(rm.signing_bytes(b"x"), b"nsclient-release/manifest/v1\0x")

    def test_garbage_signatures_are_refused(self) -> None:
        self.assertFalse(rm.verify(self.MANIFEST, "not base64 !!", [self.public]))
        self.assertFalse(rm.verify(self.MANIFEST, "", [self.public]))

    def test_a_non_ed25519_key_is_refused(self) -> None:
        rsa = subprocess.run(
            ["openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:2048"], capture_output=True
        ).stdout.decode("ascii")
        with self.assertRaises(rm.ManifestError):
            rm.sign(self.MANIFEST, rsa)

    def test_command_line_create_sign_verify(self) -> None:
        import os

        with tempfile.TemporaryDirectory() as tmp:
            package = Path(tmp) / "NSCP-0.31.0-x64.msi"
            package.write_bytes(b"msi")
            manifest = Path(tmp) / "NSCP-0.31.0-manifest.json"
            self.assertEqual(rm.main(["create", "--version", "0.31.0", "--output", str(manifest), str(package)]), 0)
            os.environ["RM_TEST_KEY"] = self.key
            try:
                self.assertEqual(rm.main(["sign", "--key-env", "RM_TEST_KEY", str(manifest)]), 0)
                self.assertEqual(rm.main(["verify", "--key-env", "RM_TEST_KEY", str(manifest)]), 0)
                manifest.write_bytes(manifest.read_bytes() + b"\n")
                self.assertEqual(rm.main(["verify", "--key-env", "RM_TEST_KEY", str(manifest)]), 1)
                os.environ["RM_TEST_KEY"] = ""
                self.assertEqual(rm.main(["sign", "--key-env", "RM_TEST_KEY", str(manifest)]), 1)
            finally:
                del os.environ["RM_TEST_KEY"]


if __name__ == "__main__":
    unittest.main()
