// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "exporter_config.hpp"

#include <gtest/gtest.h>

TEST(ExporterUrl, ReadsHostPortAndPath) {
  exporters::endpoint e;
  std::string error;
  ASSERT_TRUE(exporters::parse_url("http://127.0.0.1:9100/metrics", e, error)) << error;
  EXPECT_EQ(e.host, "127.0.0.1");
  EXPECT_EQ(e.port, "9100");
  EXPECT_EQ(e.path, "/metrics");
  EXPECT_EQ(e.authority, "127.0.0.1:9100");
}

TEST(ExporterUrl, DefaultsThePortAndThePath) {
  exporters::endpoint e;
  std::string error;
  ASSERT_TRUE(exporters::parse_url("HTTP://localhost", e, error)) << error;
  EXPECT_EQ(e.host, "localhost");
  EXPECT_EQ(e.port, "80");
  EXPECT_EQ(e.path, "/");
}

TEST(ExporterUrl, KeepsTheQueryAndDropsTheFragment) {
  exporters::endpoint e;
  std::string error;
  ASSERT_TRUE(exporters::parse_url("http://localhost:9115/probe?module=http_2xx&target=example.com#top", e, error)) << error;
  EXPECT_EQ(e.path, "/probe?module=http_2xx&target=example.com");
  ASSERT_TRUE(exporters::parse_url("http://localhost:9115?x=1", e, error)) << error;
  EXPECT_EQ(e.path, "/?x=1");
}

TEST(ExporterUrl, ReadsAnIpv6Address) {
  exporters::endpoint e;
  std::string error;
  ASSERT_TRUE(exporters::parse_url("http://[::1]:9100/metrics", e, error)) << error;
  EXPECT_EQ(e.host, "::1");
  EXPECT_EQ(e.port, "9100");
  EXPECT_EQ(e.authority, "[::1]:9100");
}

TEST(ExporterUrl, RefusesWhatItCannotFetch) {
  exporters::endpoint e;
  std::string error;
  EXPECT_FALSE(exporters::parse_url("", e, error));
  EXPECT_FALSE(exporters::parse_url("https://127.0.0.1:9100/metrics", e, error));
  EXPECT_NE(error.find("https"), std::string::npos);
  EXPECT_FALSE(exporters::parse_url("127.0.0.1:9100/metrics", e, error));
  EXPECT_FALSE(exporters::parse_url("file:///etc/passwd", e, error));
  EXPECT_FALSE(exporters::parse_url("http:///metrics", e, error));
  EXPECT_FALSE(exporters::parse_url("http://user:secret@127.0.0.1/metrics", e, error));
  EXPECT_FALSE(exporters::parse_url("http://127.0.0.1:0/metrics", e, error));
  EXPECT_FALSE(exporters::parse_url("http://127.0.0.1:99999/metrics", e, error));
  EXPECT_FALSE(exporters::parse_url("http://127.0.0.1:91x/metrics", e, error));
  EXPECT_FALSE(exporters::parse_url("http://[::1/metrics", e, error));
}

TEST(ExporterUrl, RefusesWhatWouldEndTheRequestLine) {
  // The path goes on a request line the agent writes: a line break in it
  // would let a setting add headers, or a second request.
  exporters::endpoint e;
  std::string error;
  EXPECT_FALSE(exporters::parse_url("http://127.0.0.1:9100/metrics\r\nX-Injected: 1", e, error));
  EXPECT_FALSE(exporters::parse_url("http://127.0.0.1:9100/metrics HTTP/1.1", e, error));
}

TEST(ExporterName, IsHeldToWhatAUrlSegmentCanCarry) {
  EXPECT_TRUE(exporters::valid_name("node"));
  EXPECT_TRUE(exporters::valid_name("windows_exporter-2"));
  EXPECT_FALSE(exporters::valid_name(""));
  EXPECT_FALSE(exporters::valid_name("a/b"));
  EXPECT_FALSE(exporters::valid_name(".."));
  EXPECT_FALSE(exporters::valid_name("a b"));
  // Would be read as an option where the name is an argument.
  EXPECT_FALSE(exporters::valid_name("--help"));
  EXPECT_FALSE(exporters::valid_name("-n"));
  EXPECT_FALSE(exporters::valid_name("_n"));
  EXPECT_FALSE(exporters::valid_name(std::string(65, 'a')));
}

TEST(ExporterPresets, EachPresetIsANameAndALoopbackUrl) {
  ASSERT_NE(exporters::find_preset("node"), nullptr);
  ASSERT_NE(exporters::find_preset("windows"), nullptr);
  EXPECT_EQ(exporters::find_preset("nope"), nullptr);
  for (const exporters::preset &p : exporters::presets()) {
    EXPECT_TRUE(exporters::valid_name(p.name));
    exporters::endpoint e;
    std::string error;
    EXPECT_TRUE(exporters::parse_url(p.url, e, error)) << p.name << ": " << error;
    // Loopback only: a preset must not point the agent at the network.
    EXPECT_EQ(e.host, "127.0.0.1") << p.name;
  }
}
