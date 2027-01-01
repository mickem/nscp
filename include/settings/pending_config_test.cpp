// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <map>
#include <settings/pending_config.hpp>
#include <settings/test_helpers.hpp>

using settings_test::read_file;
using settings_test::temp_dir;
using settings_test::write_file;

namespace pending = settings::pending;

namespace {
// The staged file one second (or more) away from the target, since the
// refusal below compares whole-second modification times.
void age(const boost::filesystem::path &file, const int seconds) {
  boost::filesystem::last_write_time(file, boost::filesystem::last_write_time(file) + seconds);
}
}  // namespace

TEST(pending_config, changed_keys_names_what_differs_and_nothing_else) {
  std::list<pending::key_change> changes;
  ASSERT_TRUE(pending::changed_keys("[/a]\nsame=1\nedited=old\nremoved=x\n", "[/a]\nsame=1\nedited=new\n[/b]\nadded=y\n", changes));

  ASSERT_EQ(3u, changes.size());
  std::map<std::string, pending::key_change::kind> by_name;
  for (const pending::key_change &change : changes) by_name[change.path + "." + change.key] = change.what;
  EXPECT_EQ(pending::key_change::kind::modified, by_name.at("/a.edited"));
  EXPECT_EQ(pending::key_change::kind::removed, by_name.at("/a.removed"));
  EXPECT_EQ(pending::key_change::kind::added, by_name.at("/b.added"));
}

// Names from the staged file are printed to the terminal of whoever installs
// it, and the staged file is not theirs.
TEST(pending_config, printable_escapes_what_a_terminal_would_act_on) {
  EXPECT_EQ("plain key", pending::printable("plain key"));
  EXPECT_EQ("a\\x0d\\x1b[2Kb", pending::printable("a\r\x1b[2Kb"));
  EXPECT_EQ("\\x7f", pending::printable("\x7f"));
  // Anything outside printable ASCII is escaped, a direction override
  // (U+202E) included, and so is the backslash that marks an escape.
  EXPECT_EQ("r\\xc3\\xa4k", pending::printable("r\xc3\xa4k"));
  EXPECT_EQ("\\xe2\\x80\\xae", pending::printable("\xe2\x80\xae"));
  EXPECT_EQ("a\\x5cb", pending::printable("a\\b"));
}

TEST(pending_config, a_missing_file_is_writable_when_its_folder_is) {
  temp_dir dir;
  EXPECT_TRUE(pending::probe_writable(dir.file("nope.ini").string()).writable);
}

TEST(pending_config, apply_installs_the_staged_file_and_removes_it) {
  temp_dir dir;
  auto target = dir.file("nsclient.ini");
  auto staged = dir.file("nsclient.ini.pending");
  write_file(target, "[/a]\nkey=old\n");
  write_file(staged, "[/a]\nkey=new\n");
  age(staged, 5);

  const pending::apply_result result = pending::apply(staged.string(), target.string(), false, false);

  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_EQ(1u, result.changes.size());
  EXPECT_EQ("key", result.changes.front().key);
  EXPECT_EQ("[/a]\nkey=new\n", read_file(target));
  EXPECT_FALSE(boost::filesystem::exists(staged));
  EXPECT_FALSE(boost::filesystem::exists(target.string() + ".new"));
}

TEST(pending_config, a_dry_run_reports_and_changes_nothing) {
  temp_dir dir;
  auto target = dir.file("nsclient.ini");
  auto staged = dir.file("nsclient.ini.pending");
  write_file(target, "[/a]\nkey=old\n");
  write_file(staged, "[/a]\nkey=new\n");
  age(staged, 5);

  const pending::apply_result result = pending::apply(staged.string(), target.string(), false, true);

  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_EQ(1u, result.changes.size());
  EXPECT_EQ("[/a]\nkey=old\n", read_file(target));
  EXPECT_TRUE(boost::filesystem::exists(staged));
}

// The staged file is a whole configuration: installing one that predates an
// edit made by hand would undo that edit without a word.
TEST(pending_config, apply_refuses_when_the_target_changed_after_staging) {
  temp_dir dir;
  auto target = dir.file("nsclient.ini");
  auto staged = dir.file("nsclient.ini.pending");
  write_file(staged, "[/a]\nkey=new\n");
  write_file(target, "[/a]\nkey=edited by hand\n");
  age(target, 5);

  const pending::apply_result refused = pending::apply(staged.string(), target.string(), false, false);
  EXPECT_FALSE(refused.ok);
  EXPECT_NE(std::string::npos, refused.error.find("--force")) << refused.error;
  EXPECT_EQ("[/a]\nkey=edited by hand\n", read_file(target));
  EXPECT_TRUE(boost::filesystem::exists(staged));

  const pending::apply_result forced = pending::apply(staged.string(), target.string(), true, false);
  ASSERT_TRUE(forced.ok) << forced.error;
  EXPECT_EQ("[/a]\nkey=new\n", read_file(target));
}

TEST(pending_config, apply_says_so_when_nothing_is_staged) {
  temp_dir dir;
  auto target = dir.file("nsclient.ini");
  write_file(target, "[/a]\nkey=old\n");
  const pending::apply_result result = pending::apply(dir.file("absent").string(), target.string(), false, false);
  EXPECT_FALSE(result.ok);
  EXPECT_EQ("[/a]\nkey=old\n", read_file(target));
}

#ifndef WIN32
// Who may read the credentials must not change because a setting did.
TEST(pending_config, apply_keeps_the_mode_of_the_file_it_replaces) {
  temp_dir dir;
  auto target = dir.file("nsclient.ini");
  auto staged = dir.file("nsclient.ini.pending");
  write_file(target, "[/a]\nkey=old\n");
  ASSERT_EQ(0, ::chmod(target.string().c_str(), 0640));
  ASSERT_TRUE(pending::write_private_file(staged.string(), "[/a]\nkey=new\n").empty());
  age(staged, 5);

  ASSERT_TRUE(pending::apply(staged.string(), target.string(), false, false).ok);

  struct stat info {};
  ASSERT_EQ(0, ::stat(target.string().c_str(), &info));
  EXPECT_EQ(static_cast<mode_t>(0640), info.st_mode & 0777);
}

// Read by root, written by the service account: a link in its place would
// have root install whatever file the link names as the configuration.
TEST(pending_config, apply_refuses_a_staged_file_that_is_a_link) {
  temp_dir dir;
  auto target = dir.file("nsclient.ini");
  auto elsewhere = dir.file("elsewhere");
  auto staged = dir.file("nsclient.ini.pending");
  write_file(target, "[/a]\nkey=old\n");
  write_file(elsewhere, "[/a]\nkey=planted\n");
  ASSERT_EQ(0, ::symlink(elsewhere.string().c_str(), staged.string().c_str()));

  const pending::apply_result result = pending::apply(staged.string(), target.string(), true, false);

  EXPECT_FALSE(result.ok);
  EXPECT_NE(std::string::npos, result.error.find("symbolic link")) << result.error;
  EXPECT_EQ("[/a]\nkey=old\n", read_file(target));
}
#endif

#ifndef WIN32
// No file to take the owner and mode from: the agent still has to be able to
// read what is installed, so it gets the folder's group and the packaged mode.
TEST(pending_config, apply_without_a_file_to_replace_installs_one_the_group_can_read) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pending-%%%%%%%%");
  boost::filesystem::create_directories(dir);
  const std::string staged = (dir / "staged.ini").string();
  const std::string target = (dir / "target.ini").string();
  ASSERT_EQ("", settings::pending::write_private_file(staged, "[/foo]\nbar=baz\n"));

  const settings::pending::apply_result result = settings::pending::apply(staged, target, false, false);
  ASSERT_TRUE(result.ok) << result.error;

  struct stat info {};
  struct stat folder {};
  ASSERT_EQ(0, ::stat(target.c_str(), &info));
  ASSERT_EQ(0, ::stat(dir.string().c_str(), &folder));
  EXPECT_EQ(static_cast<mode_t>(0640), info.st_mode & 07777);
  EXPECT_EQ(folder.st_gid, info.st_gid);
  boost::filesystem::remove_all(dir);
}

// Written under another name and renamed, so a reader never sees half of it.
TEST(pending_config, a_private_file_is_replaced_whole_and_leaves_nothing_behind) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pending-%%%%%%%%");
  boost::filesystem::create_directories(dir);
  const std::string file = (dir / "staged.ini").string();
  ASSERT_EQ("", settings::pending::write_private_file(file, "first"));
  ASSERT_EQ("", settings::pending::write_private_file(file, "second"));

  std::string content;
  ASSERT_EQ("", settings::pending::read_staged_file(file, content));
  EXPECT_EQ("second", content);
  EXPECT_FALSE(boost::filesystem::exists(file + ".partial"));
  struct stat info {};
  ASSERT_EQ(0, ::stat(file.c_str(), &info));
  EXPECT_EQ(static_cast<mode_t>(0600), info.st_mode & 07777);
  boost::filesystem::remove_all(dir);
}
// Where hard links to files of others are allowed, the service account could
// stage a second name for a file only root may read.
TEST(pending_config, a_staged_file_with_a_second_name_is_refused) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pending-%%%%%%%%");
  boost::filesystem::create_directories(dir);
  const std::string secret = (dir / "secret").string();
  const std::string staged = (dir / "staged.ini").string();
  ASSERT_EQ("", settings::pending::write_private_file(secret, "[/secret]\nkey=value\n"));
  ASSERT_EQ(0, ::link(secret.c_str(), staged.c_str()));

  const settings::pending::apply_result result = settings::pending::apply(staged, (dir / "target.ini").string(), false, false);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(std::string::npos, result.error.find("hard link")) << result.error;
  EXPECT_FALSE(boost::filesystem::exists(dir / "target.ini"));
  boost::filesystem::remove_all(dir);
}

// The staged file says what it was built on, and that - not the clock - is
// what refuses a configuration that changed in between.
TEST(pending_config, apply_refuses_a_target_that_is_not_what_the_staged_file_was_built_on) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pending-%%%%%%%%");
  boost::filesystem::create_directories(dir);
  const std::string staged = (dir / "staged.ini").string();
  const std::string target = (dir / "target.ini").string();
  const std::string original = "[/foo]\nbar=baz\n";
  ASSERT_EQ("", settings::pending::write_private_file(target, "[/foo]\nbar=replaced\n"));
  // Older than the staged file by the clock: only the content tells.
  boost::filesystem::last_write_time(target, std::time(nullptr) - 3600);
  ASSERT_EQ("", settings::pending::write_private_file(
                    staged, settings::pending::with_built_on("[/foo]\nbar=changed\n", settings::pending::fingerprint(original))));

  settings::pending::apply_result result = settings::pending::apply(staged, target, false, false);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(std::string::npos, result.error.find("--force")) << result.error;

  result = settings::pending::apply(staged, target, true, false);
  ASSERT_TRUE(result.ok) << result.error;
  std::string installed;
  ASSERT_EQ("", settings::pending::read_staged_file(target, installed));
  EXPECT_NE(std::string::npos, installed.find("bar=changed"));
  EXPECT_EQ(std::string::npos, installed.find("nscp-staged-from")) << "the bookkeeping line is not configuration";
  boost::filesystem::remove_all(dir);
}

TEST(pending_config, apply_installs_when_the_target_is_what_the_staged_file_was_built_on) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pending-%%%%%%%%");
  boost::filesystem::create_directories(dir);
  const std::string staged = (dir / "staged.ini").string();
  const std::string target = (dir / "target.ini").string();
  const std::string original = "[/foo]\nbar=baz\n";
  ASSERT_EQ("", settings::pending::write_private_file(
                    staged, settings::pending::with_built_on("[/foo]\nbar=changed\n", settings::pending::fingerprint(original))));
  // Written after the staged file: by the clock alone this would be refused.
  ASSERT_EQ("", settings::pending::write_private_file(target, original));
  boost::filesystem::last_write_time(target, std::time(nullptr) + 3600);

  const settings::pending::apply_result result = settings::pending::apply(staged, target, false, false);
  EXPECT_TRUE(result.ok) << result.error;
  boost::filesystem::remove_all(dir);
}

// A configuration that is a link is installed where the link points: the
// link stays a link, and the file behind it is the one that changes.
TEST(pending_config, apply_follows_a_linked_target_and_leaves_the_link) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pending-%%%%%%%%");
  boost::filesystem::create_directories(dir / "managed");
  const std::string staged = (dir / "staged.ini").string();
  const boost::filesystem::path real = dir / "managed" / "real.ini";
  const boost::filesystem::path link = dir / "nsclient.ini";
  const std::string original = "[/foo]\nbar=baz\n";
  ASSERT_EQ("", settings::pending::write_private_file(real.string(), original));
  boost::filesystem::create_symlink(real, link);
  ASSERT_EQ("", settings::pending::write_private_file(
                    staged, settings::pending::with_built_on("[/foo]\nbar=changed\n", settings::pending::fingerprint(original))));

  const settings::pending::apply_result result = settings::pending::apply(staged, link.string(), false, false);
  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_TRUE(boost::filesystem::is_symlink(link));
  EXPECT_NE(read_file(real).find("changed"), std::string::npos);
  boost::filesystem::remove_all(dir);
}
#endif
