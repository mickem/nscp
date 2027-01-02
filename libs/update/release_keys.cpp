// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <update/update.hpp>

// The Ed25519 public keys `nscp update` accepts a release manifest from.
//
// This is the only trust anchor for self-update, which is why it is compiled
// in rather than read from the configuration: a key in a file the service
// account can write would let that account choose what root installs.
//
// The matching private key signs `NSCP-<version>-manifest.json` in
// .github/workflows/release.yml (secret RELEASE_MANIFEST_KEY). To create a
// pair:
//
//   openssl genpkey -algorithm ed25519 -out release-manifest-key.pem
//   openssl pkey -in release-manifest-key.pem -pubout
//
// Paste the public half below as one string per key, keep the private half
// only in the repository secret (and an offline backup).
//
// To rotate: add the new public key here, ship a release with both - still
// signed by the old key, so existing agents take it - then switch the secret
// to the new key and drop the old public key a few releases later. An agent
// that skipped every release carrying both keys has to be updated by hand.
//
// While the list is empty the build cannot update itself unless a key is
// passed with --public-key, and says so.
const std::vector<std::string> &self_update::release_public_keys() {
  static const std::vector<std::string> keys = {
      // "-----BEGIN PUBLIC KEY-----\n"
      // "MCowBQYDK2VwAyEA...\n"
      // "-----END PUBLIC KEY-----\n",
  };
  return keys;
}
