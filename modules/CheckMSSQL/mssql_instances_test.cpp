// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "mssql_instances.hpp"

#include <gtest/gtest.h>

#include <nscapi/nscapi_discovery_helper.hpp>

#include "mssql_facts.hpp"

namespace {
const PB::Facts::Object &record(const PB::Discovery::DiscoveryResponseMessage &m, int n) { return m.payload(0).records().values(n).object_value(); }
std::string field(const PB::Facts::Object &o, const std::string &key) {
  for (const PB::Facts::Field &f : o.fields()) {
    if (f.key() == key) return f.value().string_value();
  }
  return "";
}
}  // namespace

TEST(MssqlInstances, TheDefaultInstanceIsLocalhostAndANamedOneHasItsName) {
  EXPECT_EQ(mssql_instances::server_for("MSSQLSERVER"), "localhost");
  EXPECT_EQ(mssql_instances::server_for(""), "localhost");
  EXPECT_EQ(mssql_instances::server_for("SQLEXPRESS"), "localhost\\SQLEXPRESS");
}

TEST(MssqlInstances, EachInstanceIsARecordKeyedByTheServerToConnectTo) {
  nscapi::discovery::response out;
  mssql_instances::describe({{"MSSQLSERVER", "MSSQL16.MSSQLSERVER", "16.0.1000.6", "Developer Edition"}, {"SQLEXPRESS", "MSSQL15.SQLEXPRESS", "", ""}},
                            out);
  const PB::Discovery::DiscoveryResponseMessage m = out.to_message("mssql.instances");
  ASSERT_EQ(m.payload(0).records().values_size(), 2);
  EXPECT_EQ(field(record(m, 0), "id"), "localhost");
  EXPECT_EQ(field(record(m, 0), "instance_id"), "MSSQL16.MSSQLSERVER");
  EXPECT_EQ(field(record(m, 0), "edition"), "Developer Edition");
  EXPECT_EQ(field(record(m, 1), "id"), "localhost\\SQLEXPRESS");
  // An unknown version is omitted, not an empty field.
  for (const PB::Facts::Field &f : record(m, 1).fields()) EXPECT_NE(f.key(), "version");
}

TEST(MssqlInstances, DatabasesAreRecordsNamedAsTheChecksNameThem) {
  mssql_facts::database d;
  d.id = "orders";
  d.recovery_model = "FULL";
  d.collation = "Latin1_General_CI_AS";
  d.compatibility_level = 160;
  nscapi::discovery::response out;
  mssql_facts::describe_databases({d}, out);
  const PB::Discovery::DiscoveryResponseMessage m = out.to_message("mssql.databases");
  ASSERT_EQ(m.payload(0).records().values_size(), 1);
  EXPECT_EQ(field(record(m, 0), "id"), "orders");
  EXPECT_EQ(field(record(m, 0), "recovery_model"), "FULL");
}
