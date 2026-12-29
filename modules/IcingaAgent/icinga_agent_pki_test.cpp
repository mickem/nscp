// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for the agent's identity on disk: what is refused, and that a refusal
// or a failure half way leaves the identity that was there. An agent that
// ends up with a key from one identity and a certificate from another is
// locked out until somebody deletes the files by hand.

#include "icinga_agent_pki.hpp"

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <net/socket/socket_helpers.hpp>
#include <string>

#include "icinga_agent_pki_test_support.hpp"

using namespace icinga_agent;
using namespace icinga_agent::test_support;
namespace fs = boost::filesystem;

namespace {

const char *const kAgent = "agent.example.com";

// Key generation is what these tests spend their time on, so the identities
// are made once. None of them is changed by a test.
struct identities {
  test_ca ca{"Icinga CA"};
  test_ca other_ca{"Another CA"};
  signed_identity agent = ca.issue(kAgent);
  signed_identity renewed = ca.reissue(agent, kAgent);
  signed_identity same_name = ca.issue(kAgent);  // the same endpoint, another key
  signed_identity stranger = ca.reissue(agent, "someone-else");
  static const identities &get() {
    static const identities instance;
    return instance;
  }
};

class IcingaAgentPki : public ::testing::Test {
 protected:
  // A folder that does not exist yet: creating it is the code's job.
  scratch_folder scratch_;
  pki_paths paths_ = pki_paths::for_endpoint((scratch_.path() / "security" / "icinga").string(), kAgent);
  const identities &ids_ = identities::get();

  void write_identity(const signed_identity &id, const std::string &ca_pem) {
    fs::create_directories(fs::path(paths_.key).parent_path());
    write_file(paths_.key, id.key_pem);
    write_file(paths_.certificate, id.cert_pem);
    write_file(paths_.ca, ca_pem);
  }

  // Nothing but the identity: no temporary or saved copy was left behind.
  std::size_t files_in_folder() const {
    std::size_t count = 0;
    for (fs::directory_iterator it(fs::path(paths_.key).parent_path()), end; it != end; ++it) ++count;
    return count;
  }
};

}  // namespace

TEST_F(IcingaAgentPki, PathsAreNamedTheWayIcingaNamesThem) {
  const fs::path folder = scratch_.path() / "security" / "icinga";
  EXPECT_EQ(fs::path(paths_.certificate), folder / "agent.example.com.crt");
  EXPECT_EQ(fs::path(paths_.key), folder / "agent.example.com.key");
  EXPECT_EQ(fs::path(paths_.ca), folder / "ca.crt");
}

// ============================================================================
// The bootstrap certificate
// ============================================================================

TEST_F(IcingaAgentPki, TheFirstStartGeneratesASelfSignedPairAndTheNextKeepsIt) {
  EXPECT_FALSE(ensure_bootstrap_certificate(paths_, kAgent)) << "nothing was there to be unusable";
  EXPECT_FALSE(is_signed(paths_.certificate));
  const std::string key = read_file(paths_.key);
  const std::string certificate = read_file(paths_.certificate);
  EXPECT_NE(key.find("PRIVATE KEY"), std::string::npos);
  EXPECT_EQ(files_in_folder(), 2u);

  EXPECT_FALSE(ensure_bootstrap_certificate(paths_, kAgent));
  EXPECT_EQ(read_file(paths_.key), key) << "a usable key must never be replaced";
  EXPECT_EQ(read_file(paths_.certificate), certificate);
}

TEST_F(IcingaAgentPki, APairThatDoesNotBelongTogetherIsReplacedAndReported) {
  write_identity(ids_.agent, ids_.ca.cert_pem());
  write_file(paths_.key, ids_.same_name.key_pem);

  EXPECT_TRUE(ensure_bootstrap_certificate(paths_, kAgent)) << "the operator has to be told the agent must be signed again";
  EXPECT_FALSE(is_signed(paths_.certificate));
  EXPECT_NE(read_file(paths_.key), ids_.same_name.key_pem);
  EXPECT_FALSE(ensure_bootstrap_certificate(paths_, kAgent)) << "the replacement is a pair";
}

TEST_F(IcingaAgentPki, IsSignedNeedsAReadableCertificateFromAnIssuer) {
  EXPECT_FALSE(is_signed(paths_.certificate)) << "no file";
  write_identity(ids_.agent, ids_.ca.cert_pem());
  EXPECT_TRUE(is_signed(paths_.certificate));
  EXPECT_FALSE(is_signed(paths_.ca)) << "the CA is self-signed";
  write_file(paths_.certificate, "not a certificate");
  EXPECT_FALSE(is_signed(paths_.certificate));
}

// ============================================================================
// pki::UpdateCertificate: what the master sent
// ============================================================================

TEST_F(IcingaAgentPki, ASignedCertificateAndItsCaAreStored) {
  write_identity(ids_.agent, ids_.other_ca.cert_pem());
  store_signed_certificate(paths_, kAgent, ids_.renewed.cert_pem, ids_.ca.cert_pem());
  EXPECT_EQ(read_file(paths_.certificate), ids_.renewed.cert_pem);
  EXPECT_EQ(read_file(paths_.ca), ids_.ca.cert_pem());
  EXPECT_EQ(read_file(paths_.key), ids_.agent.key_pem);
  EXPECT_EQ(files_in_folder(), 3u);
}

TEST_F(IcingaAgentPki, WithoutACaTheStoredOneDecides) {
  write_identity(ids_.agent, ids_.ca.cert_pem());
  store_signed_certificate(paths_, kAgent, ids_.renewed.cert_pem, "");
  EXPECT_EQ(read_file(paths_.certificate), ids_.renewed.cert_pem);
  EXPECT_EQ(read_file(paths_.ca), ids_.ca.cert_pem());
}

TEST_F(IcingaAgentPki, ACertificateTheAgentCannotUseReplacesNothing) {
  write_identity(ids_.agent, ids_.ca.cert_pem());
  const auto refused = [this](const std::string &cert_pem, const std::string &ca_pem) {
    const std::string why = error_of([&] { store_signed_certificate(paths_, kAgent, cert_pem, ca_pem); });
    EXPECT_EQ(read_file(paths_.certificate), ids_.agent.cert_pem) << why;
    EXPECT_EQ(read_file(paths_.ca), ids_.ca.cert_pem()) << why;
    EXPECT_EQ(files_in_folder(), 3u) << why;
    return why;
  };

  EXPECT_NE(refused("garbage", "").find("is not a readable PEM certificate"), std::string::npos);
  EXPECT_NE(refused(ids_.same_name.cert_pem, "").find("is not for this agent's key"), std::string::npos);
  EXPECT_NE(refused(ids_.stranger.cert_pem, "").find("is for 'someone-else', not for this agent"), std::string::npos);
  EXPECT_NE(refused(ids_.renewed.cert_pem, ids_.other_ca.cert_pem()).find("was not issued by the Icinga CA"), std::string::npos);
  EXPECT_NE(refused(ids_.renewed.cert_pem, "garbage").find("The CA in pki::UpdateCertificate is not a readable"), std::string::npos);

  fs::remove(paths_.ca);
  EXPECT_NE(error_of([this] { store_signed_certificate(paths_, kAgent, ids_.renewed.cert_pem, ""); }).find("carried no CA and none is stored"),
            std::string::npos);
  fs::remove(paths_.key);
  EXPECT_NE(error_of([this] { store_signed_certificate(paths_, kAgent, ids_.renewed.cert_pem, ids_.ca.cert_pem()); }).find("Cannot read the agent's own key"),
            std::string::npos);
  EXPECT_EQ(read_file(paths_.certificate), ids_.agent.cert_pem);
}

// ============================================================================
// Importing an identity made elsewhere
// ============================================================================

TEST_F(IcingaAgentPki, AnIdentityThatCannotWorkIsRefusedWithTheReason) {
  const auto why = [this](const std::string &cert, const std::string &key, const std::string &ca) {
    return error_of([&] { check_identity(kAgent, cert, key, ca); });
  };
  const signed_identity &agent = ids_.agent;
  const std::string ca = ids_.ca.cert_pem();

  EXPECT_EQ(why(agent.cert_pem, agent.key_pem, ca), "");
  EXPECT_EQ(why("garbage", agent.key_pem, ca), "The certificate is not a readable PEM certificate");
  EXPECT_EQ(why(agent.cert_pem, "garbage", ca), "The key is not a readable, unencrypted PEM private key");
  EXPECT_EQ(why(agent.cert_pem, ids_.same_name.key_pem, ca), "The certificate and the key do not belong together");
  EXPECT_EQ(why(ids_.stranger.cert_pem, agent.key_pem, ca), "The certificate is for 'someone-else', not for the endpoint 'agent.example.com'");
  EXPECT_EQ(why(agent.cert_pem, agent.key_pem, "garbage"), "The CA is not a readable PEM certificate");
  EXPECT_EQ(why(agent.cert_pem, agent.key_pem, ids_.other_ca.cert_pem()), "The certificate was not issued by the CA beside it");

  const socket_helpers::generated_certificate bootstrap = socket_helpers::generate_self_signed(kAgent, 2048, 1, false);
  EXPECT_EQ(why(bootstrap.cert_pem, bootstrap.key_pem, ca), "The certificate is self-signed: the Icinga CA has not signed this agent yet");
}

TEST_F(IcingaAgentPki, ACaFileMayHoldMoreThanOneCertificate) {
  EXPECT_NO_THROW(check_identity(kAgent, ids_.agent.cert_pem, ids_.agent.key_pem, ids_.other_ca.cert_pem() + ids_.ca.cert_pem()));
}

TEST_F(IcingaAgentPki, AnImportReplacesTheWholeIdentity) {
  write_identity(ids_.same_name, ids_.other_ca.cert_pem());
  import_identity(paths_, kAgent, ids_.agent.cert_pem, ids_.agent.key_pem, ids_.ca.cert_pem());
  EXPECT_EQ(read_file(paths_.key), ids_.agent.key_pem);
  EXPECT_EQ(read_file(paths_.certificate), ids_.agent.cert_pem);
  EXPECT_EQ(read_file(paths_.ca), ids_.ca.cert_pem());
  EXPECT_EQ(files_in_folder(), 3u) << "staged or saved copies were left behind, a private key among them";
#ifndef WIN32
  EXPECT_EQ(fs::status(paths_.key).permissions() & fs::perms_mask, fs::owner_read | fs::owner_write);
#endif
}

TEST_F(IcingaAgentPki, AnImportThatFailsHalfWayPutsTheOldIdentityBack) {
  write_identity(ids_.same_name, ids_.other_ca.cert_pem());
  // The CA is the last of the three to be replaced, and setting the old one
  // aside fails: its place is taken by a folder that is not empty. By then
  // the new key and certificate are already in place.
  const fs::path in_the_way = paths_.ca + ".old";
  fs::create_directories(in_the_way / "occupied");

  const std::string why = error_of([this] { import_identity(paths_, kAgent, ids_.agent.cert_pem, ids_.agent.key_pem, ids_.ca.cert_pem()); });

  EXPECT_NE(why.find("Failed to set " + paths_.ca + " aside"), std::string::npos) << why;
  EXPECT_EQ(read_file(paths_.key), ids_.same_name.key_pem);
  EXPECT_EQ(read_file(paths_.certificate), ids_.same_name.cert_pem);
  EXPECT_EQ(read_file(paths_.ca), ids_.other_ca.cert_pem());
  EXPECT_EQ(files_in_folder(), 4u) << "only the identity and the folder in the way may be left";
}
