// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The Unix data source of check_file_security: mode bits and POSIX ACLs turned
// into access entries, the program behind a systemd unit, and the command run
// end to end against scratch files whose mode the test sets itself.

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/xattr.h>
#endif

#include <boost/filesystem.hpp>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fstream>

#include "check_file_security_unix.hpp"

namespace {

using file_security_filter::ace;
using file_security_filter::filter_obj;
using file_security_posix::acl_entry;
namespace posix = file_security_posix;

// A made-up account database, so the tests do not depend on the host's.
std::string fake_user(const unsigned long uid) {
  if (uid == 0) return "root";
  if (uid == 33) return "www-data";
  if (uid == 1000) return "alice";
  return {};
}
std::string fake_group(const unsigned long gid) {
  if (gid == 0) return "root";
  if (gid == 4) return "adm";
  if (gid == 33) return "www-data";
  return {};
}

posix::identity file_of(const unsigned long uid, const unsigned long gid, const unsigned long mode, const bool is_dir = false) {
  posix::identity id;
  id.uid = uid;
  id.gid = gid;
  id.mode = mode;
  id.is_dir = is_dir;
  return id;
}

std::string render(const std::vector<ace> &aces) {
  filter_obj obj;
  file_security_filter::apply_aces(obj, aces, {});
  return obj.get_dacl();
}

std::vector<unsigned char> acl_blob(const std::vector<acl_entry> &entries, const unsigned version = 2) {
  std::vector<unsigned char> blob = {static_cast<unsigned char>(version), 0, 0, 0};
  for (const acl_entry &entry : entries) {
    blob.push_back(static_cast<unsigned char>(entry.tag & 0xff));
    blob.push_back(static_cast<unsigned char>(entry.tag >> 8));
    blob.push_back(static_cast<unsigned char>(entry.perm & 0xff));
    blob.push_back(0);
    for (int shift = 0; shift < 32; shift += 8) blob.push_back(static_cast<unsigned char>((entry.id >> shift) & 0xff));
  }
  return blob;
}

struct scratch_dir {
  scratch_dir() : root(boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-file-security-unix-%%%%-%%%%")) {
    boost::filesystem::create_directories(root);
  }
  ~scratch_dir() {
    boost::system::error_code ec;
    boost::filesystem::remove_all(root, ec);
  }
  std::string file(const std::string &name, const mode_t mode, const std::string &content = "x") const {
    const std::string path = (root / name).string();
    boost::filesystem::create_directories(boost::filesystem::path(path).parent_path());
    std::ofstream(path.c_str()) << content;
    // chmod, not the create mode: the umask must not decide what is tested.
    EXPECT_EQ(0, ::chmod(path.c_str(), mode));
    return path;
  }
  boost::filesystem::path root;
};

struct result {
  PB::Common::ResultCode code;
  std::string text;
};
// A freshly constructed policy is in `any` mode: no gate at all.
check::access::path_policy unrestricted() { return check::access::path_policy("file", "files", "/settings/security"); }
check::access::path_policy allowing(const std::string &list) {
  check::access::path_policy policy = unrestricted();
  policy.set_mode("allowed");
  policy.set_allow_list(list);
  return policy;
}

result run(const std::vector<std::string> &args, const check::access::path_policy &access = unrestricted()) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_file_security");
  for (const std::string &a : args) request.add_arguments(a);
  PB::Commands::QueryResponseMessage::Response response;
  check_file_security_command::check(request, &response, access);
  result r;
  r.code = response.result();
  for (int i = 0; i < response.lines_size(); ++i) r.text += response.lines(i).message();
  return r;
}

const std::string me = std::to_string(static_cast<unsigned long>(::getuid()));

// The first program of a unit, for the cases that are about finding the unit.
std::string first_program(const std::vector<std::string> &dirs, const std::string &service, std::string &error) {
  error.clear();
  const std::vector<posix::unit_command> programs = posix::unit_programs(dirs, {}, service, error);
  return programs.empty() ? std::string() : programs.front().program;
}

#ifdef __linux__
// Give `path` a real POSIX ACL the way setfacl does, without needing setfacl.
// False when the file system under the temp directory keeps no ACLs, or when
// the tests run in a user namespace that has no mapping for the ids used.
bool set_acl(const std::string &path, const bool default_acl, const std::vector<acl_entry> &entries) {
  const std::vector<unsigned char> blob = acl_blob(entries);
  return ::setxattr(path.c_str(), default_acl ? "system.posix_acl_default" : "system.posix_acl_access", blob.data(), blob.size(), 0) == 0;
}
#endif

}  // namespace

// ── Mode bits ────────────────────────────────────────────────────────────────

TEST(check_file_security_unix, mode_is_four_octal_digits_with_the_special_bits) {
  EXPECT_EQ("0644", posix::mode_string(0100644));
  EXPECT_EQ("4755", posix::mode_string(0104755));
  EXPECT_EQ("1777", posix::mode_string(0041777));
  EXPECT_EQ("0000", posix::mode_string(0100000));
}

TEST(check_file_security_unix, mode_bits_become_owner_group_and_other_entries) {
  std::vector<ace> aces;
  EXPECT_FALSE(posix::build_entries(file_of(33, 4, 0100640), {}, {}, fake_user, fake_group, aces));

  ASSERT_EQ(3u, aces.size());
  EXPECT_EQ("user:www-data(rw-), group:adm(r--), other(---)", render(aces));
  EXPECT_EQ("uid:33", aces[0].sid);
  EXPECT_TRUE(aces[0].owner);
  EXPECT_FALSE(aces[0].trusted);
  EXPECT_EQ("gid:4", aces[1].sid);
  EXPECT_FALSE(aces[1].owner);
  EXPECT_TRUE(aces[2].world);
}

TEST(check_file_security_unix, root_and_the_root_group_are_the_system) {
  std::vector<ace> aces;
  posix::build_entries(file_of(0, 0, 0100664), {}, {}, fake_user, fake_group, aces);

  EXPECT_TRUE(aces[0].trusted);
  EXPECT_TRUE(aces[1].trusted);
  EXPECT_FALSE(aces[2].trusted);

  filter_obj obj;
  file_security_filter::apply_aces(obj, aces, {});
  EXPECT_EQ(0, obj.get_unexpected_write());
  EXPECT_EQ("user:root, group:root", obj.get_writable());
}

TEST(check_file_security_unix, an_id_without_an_account_is_shown_as_the_number) {
  std::vector<ace> aces;
  posix::build_entries(file_of(4242, 4343, 0100600), {}, {}, fake_user, fake_group, aces);
  EXPECT_EQ("user:4242(rw-), group:4343(---), other(---)", render(aces));
}

// ── POSIX ACLs ───────────────────────────────────────────────────────────────

TEST(check_file_security_unix, the_acl_attribute_is_decoded) {
  std::vector<acl_entry> entries;
  ASSERT_TRUE(posix::parse_acl(acl_blob({{posix::tag_user_obj, 6, 0xffffffff}, {posix::tag_user, 6, 1000}, {posix::tag_mask, 4, 0xffffffff}}), entries));
  ASSERT_EQ(3u, entries.size());
  EXPECT_EQ(static_cast<unsigned>(posix::tag_user), entries[1].tag);
  EXPECT_EQ(6u, entries[1].perm);
  EXPECT_EQ(1000ul, entries[1].id);

  EXPECT_TRUE(posix::parse_acl({}, entries));  // no attribute at all
  EXPECT_TRUE(entries.empty());
}

TEST(check_file_security_unix, an_acl_that_cannot_be_decoded_is_refused) {
  std::vector<acl_entry> entries;
  EXPECT_FALSE(posix::parse_acl(acl_blob({{posix::tag_user, 6, 1000}}, 3), entries));  // unknown version
  EXPECT_FALSE(posix::parse_acl({2, 0, 0}, entries));                                  // short header
  std::vector<unsigned char> truncated = acl_blob({{posix::tag_user, 6, 1000}});
  truncated.pop_back();
  EXPECT_FALSE(posix::parse_acl(truncated, entries));
}

TEST(check_file_security_unix, a_named_acl_user_with_write_is_found_behind_a_harmless_mode) {
  // `setfacl -m u:alice:rw` on a root:root 0640 file leaves the mode at 0660 -
  // the group bits now show the mask - while root's group still only reads.
  const std::vector<acl_entry> access = {{posix::tag_user_obj, 6, 0}, {posix::tag_user, 6, 1000}, {posix::tag_group_obj, 4, 0},
                                         {posix::tag_mask, 6, 0},     {posix::tag_other, 0, 0}};
  std::vector<ace> aces;
  EXPECT_TRUE(posix::build_entries(file_of(0, 0, 0100660), access, {}, fake_user, fake_group, aces));
  EXPECT_EQ("user:root(rw-), user:alice(rw-), group:root(r--), other(---)", render(aces));

  filter_obj obj;
  file_security_filter::apply_aces(obj, aces, {});
  EXPECT_EQ(1, obj.get_unexpected_write());
  EXPECT_EQ("user:alice", obj.get_unexpected());
  EXPECT_EQ(4, obj.get_ace_count());
}

TEST(check_file_security_unix, the_acl_mask_caps_named_entries_and_the_owning_group) {
  // A mask of r-- takes the write bit away from everything but owner and other.
  const std::vector<acl_entry> access = {{posix::tag_user_obj, 6, 0}, {posix::tag_user, 7, 1000}, {posix::tag_group_obj, 6, 0},
                                         {posix::tag_group, 6, 4},    {posix::tag_mask, 4, 0},    {posix::tag_other, 0, 0}};
  std::vector<ace> aces;
  posix::build_entries(file_of(0, 33, 0100640), access, {}, fake_user, fake_group, aces);
  EXPECT_EQ("user:root(rw-), user:alice(r--), group:www-data(r--), group:adm(r--), other(---)", render(aces));

  filter_obj obj;
  file_security_filter::apply_aces(obj, aces, {});
  EXPECT_EQ(0, obj.get_unexpected_write());
}

TEST(check_file_security_unix, a_named_acl_entry_for_the_owner_grants_nothing) {
  // alice owns the file read-only and also has a named rw- entry. The kernel
  // answers from the owner class and never reads the named one.
  const std::vector<acl_entry> access = {{posix::tag_user_obj, 4, 0}, {posix::tag_user, 6, 1000}, {posix::tag_user, 6, 33}, {posix::tag_group_obj, 4, 0},
                                         {posix::tag_mask, 6, 0},     {posix::tag_other, 0, 0}};
  std::vector<ace> aces;
  posix::build_entries(file_of(1000, 0, 0100460), access, {}, fake_user, fake_group, aces);
  EXPECT_EQ("user:alice(r--), user:alice(rw-), user:www-data(rw-), group:root(r--), other(---)", render(aces));  // shown as stored

  filter_obj obj;
  file_security_filter::apply_aces(obj, aces, {});
  EXPECT_EQ("user:www-data", obj.get_writable());
  EXPECT_EQ("user:www-data", obj.get_unexpected());
}

TEST(check_file_security_unix, account_names_tell_case_apart) {
  std::vector<ace> aces;
  posix::build_entries(file_of(1000, 4, 0100660), {}, {}, fake_user, fake_group, aces);

  const auto verdict = [&aces](const std::string &owner, const std::string &group, const std::string &allow) {
    filter_obj obj;
    obj.case_sensitive = true;  // what inspect() sets on Unix
    obj.owner = "alice";
    obj.owner_sid = "1000";
    obj.group = "adm";
    obj.group_sid = "4";
    file_security_filter::apply_aces(obj, aces, {allow}, {owner});
    file_security_filter::apply_owner(obj, {owner});
    file_security_filter::apply_group(obj, {group});
    return std::to_string(obj.get_owner_expected()) + std::to_string(obj.get_group_expected()) + std::to_string(obj.get_unexpected_write());
  };
  EXPECT_EQ("110", verdict("alice", "adm", "group:adm"));
  EXPECT_EQ("011", verdict("Alice", "adm", "group:adm"));  // not the owner, so the owner class is a surprise too
  EXPECT_EQ("100", verdict("alice", "ADM", "group:adm"));
  EXPECT_EQ("111", verdict("alice", "adm", "group:ADM"));
  EXPECT_EQ("110", verdict("1000", "4", "gid:4"));
}

TEST(check_file_security_unix, a_minimal_acl_says_nothing_the_mode_does_not) {
  const std::vector<acl_entry> access = {{posix::tag_user_obj, 6, 0}, {posix::tag_group_obj, 4, 0}, {posix::tag_other, 4, 0}};
  std::vector<ace> aces;
  EXPECT_FALSE(posix::build_entries(file_of(0, 0, 0100644), access, {}, fake_user, fake_group, aces));
  EXPECT_EQ("user:root(rw-), group:root(r--), other(r--)", render(aces));
}

TEST(check_file_security_unix, a_default_acl_on_a_directory_is_judged_for_what_it_hands_down) {
  const std::vector<acl_entry> defaults = {{posix::tag_user_obj, 7, 0}, {posix::tag_user, 7, 1000}, {posix::tag_group_obj, 5, 0},
                                           {posix::tag_mask, 7, 0},     {posix::tag_other, 7, 0}};
  std::vector<ace> aces;
  EXPECT_TRUE(posix::build_entries(file_of(0, 0, 0040755, true), {}, defaults, fake_user, fake_group, aces));
  EXPECT_EQ("user:root(rwx), group:root(r-x), other(r-x), default:user:alice(rwx), default:other(rwx)", render(aces));

  filter_obj obj;
  file_security_filter::apply_aces(obj, aces, {});
  EXPECT_EQ(1, obj.get_world_writable());
  EXPECT_EQ("default:user:alice, default:other", obj.get_unexpected());

  // The same attribute on a regular file is not a thing; it must not be read in.
  std::vector<ace> file_aces;
  EXPECT_FALSE(posix::build_entries(file_of(0, 0, 0100644), {}, defaults, fake_user, fake_group, file_aces));
  EXPECT_EQ(3u, file_aces.size());
}

// ── systemd units ────────────────────────────────────────────────────────────

TEST(check_file_security_unix, the_program_is_cut_out_of_an_exec_start_line) {
  EXPECT_EQ("/usr/sbin/sshd", posix::exec_start_program("/usr/sbin/sshd -D $SSHD_OPTS"));
  EXPECT_EQ("/usr/sbin/sshd", posix::exec_start_program("  /usr/sbin/sshd"));
  EXPECT_EQ("/usr/bin/app", posix::exec_start_program("-/usr/bin/app --flag"));
  EXPECT_EQ("/usr/bin/app", posix::exec_start_program("@-+!:/usr/bin/app argv0"));
  EXPECT_EQ("/opt/my app/run", posix::exec_start_program("\"/opt/my app/run\" --flag"));
  EXPECT_EQ("", posix::exec_start_program("  "));
}

TEST(check_file_security_unix, a_unit_resolves_to_the_program_it_starts) {
  const scratch_dir dirs;
  const std::string etc = (dirs.root / "etc").string(), lib = (dirs.root / "lib").string();
  dirs.file("lib/app.service", 0644,
            "[Unit]\nDescription=app\n# ExecStart=/not/this\n[Service]\nType=simple\nExecStart=/usr/bin/app \\\n  --serve\nExecStartPost=/bin/true\n"
            "[Install]\nWantedBy=multi-user.target\n");

  std::string error;
  EXPECT_EQ("/usr/bin/app", first_program({etc, lib}, "app", error));          // ".service" is implied
  EXPECT_EQ("/usr/bin/app", first_program({etc, lib}, "app.service", error));
  EXPECT_EQ("", error);

  // A unit of the same name earlier on the search path replaces it outright.
  dirs.file("etc/app.service", 0644, "[Service]\nExecStart=/usr/local/bin/app\n");
  EXPECT_EQ("/usr/local/bin/app", first_program({etc, lib}, "app", error));
}

TEST(check_file_security_unix, a_drop_in_can_replace_the_command) {
  const scratch_dir dirs;
  const std::string etc = (dirs.root / "etc").string(), lib = (dirs.root / "lib").string();
  dirs.file("lib/app.service", 0644, "[Service]\nExecStart=/usr/bin/app\n");
  std::string error;

  // Adding to a unit that already has a command does not change which one runs.
  dirs.file("lib/app.service.d/10-extra.conf", 0644, "[Service]\nEnvironment=A=b\n");
  EXPECT_EQ("/usr/bin/app", first_program({etc, lib}, "app", error));

  // The documented override: clear, then set.
  dirs.file("etc/app.service.d/override.conf", 0644, "[Service]\nExecStart=\nExecStart=/opt/patched/app\n");
  EXPECT_EQ("/opt/patched/app", first_program({etc, lib}, "app", error));
}

TEST(check_file_security_unix, an_instance_is_started_from_its_template) {
  const scratch_dir dirs;
  const std::string lib = (dirs.root / "lib").string();
  dirs.file("lib/getty@.service", 0644, "[Service]\nExecStart=-/sbin/agetty -o '-p -- \\\\u' --noclear %I $TERM\n");

  std::string error;
  EXPECT_EQ("/sbin/agetty", first_program({lib}, "getty@tty1.service", error));
  EXPECT_EQ("/sbin/agetty", first_program({lib}, "getty@tty1", error));
}

TEST(check_file_security_unix, a_unit_that_is_missing_or_starts_nothing_is_an_error) {
  const scratch_dir dirs;
  const std::string lib = (dirs.root / "lib").string();
  dirs.file("lib/idle.service", 0644, "[Unit]\nDescription=starts nothing\n[Service]\nType=oneshot\n");
  dirs.file("secret.service", 0644, "[Service]\nExecStart=/bin/outside\n");

  std::string error;
  EXPECT_EQ("", first_program({lib}, "nope", error));
  EXPECT_EQ("Service not found: nope", error);
  EXPECT_EQ("", first_program({lib}, "idle", error));
  EXPECT_EQ("Service idle has no ExecStart command", error);
  // A unit name is never a path out of the unit directories.
  EXPECT_EQ("", first_program({lib}, "../secret", error));
  EXPECT_EQ("Service not found: ../secret", error);
}

TEST(check_file_security_unix, a_unit_name_with_dots_in_it_is_still_a_service) {
  const scratch_dir dirs;
  const std::string lib = (dirs.root / "lib").string();
  dirs.file("lib/snap.lxd.daemon.service", 0644, "[Service]\nExecStart=/usr/bin/snap run lxd.daemon\n");
  dirs.file("lib/backup.timer", 0644, "[Timer]\nOnCalendar=daily\n");
  dirs.file("lib/backup.timer.service", 0644, "[Service]\nExecStart=/bin/wrong\n");

  std::string error;
  EXPECT_EQ("/usr/bin/snap", first_program({lib}, "snap.lxd.daemon", error)) << error;
  EXPECT_EQ("/usr/bin/snap", first_program({lib}, "snap.lxd.daemon.service", error)) << error;
  // A name that already says what kind of unit it is, is taken at its word.
  EXPECT_EQ("", first_program({lib}, "backup.timer", error));
  EXPECT_EQ("Service backup.timer has no ExecStart command", error);
}

TEST(check_file_security_unix, every_exec_start_of_a_unit_is_returned) {
  const scratch_dir dirs;
  const std::string lib = (dirs.root / "lib").string();
  dirs.file("lib/setup.service", 0644,
            "[Service]\nType=oneshot\nExecStart=/usr/bin/first --a\nExecStart=-/opt/second\nExecStart=/usr/bin/first --b\nExecStart=/opt/third\n");

  std::string error;
  const std::vector<posix::unit_command> programs = posix::unit_programs({lib}, {}, "setup", error);
  ASSERT_EQ(3u, programs.size()) << error;  // the repeated program once
  EXPECT_EQ("/usr/bin/first", programs[0].program);
  EXPECT_EQ("/opt/second", programs[1].program);
  EXPECT_EQ("/opt/third", programs[2].program);
}

TEST(check_file_security_unix, a_semicolon_word_separates_the_commands_of_one_exec_start) {
  using v = std::vector<std::string>;
  EXPECT_EQ(v({"/usr/bin/true", "/opt/app/run.sh --x"}), posix::split_exec_start("/usr/bin/true ; /opt/app/run.sh --x"));
  EXPECT_EQ(v({"/a", "/b", "/c"}), posix::split_exec_start(" /a ;\t/b ; ; /c ; "));
  // Only a semicolon standing alone separates.
  EXPECT_EQ(v({"/bin/sh -c a;b"}), posix::split_exec_start("/bin/sh -c a;b"));
  EXPECT_EQ(v({"/bin/echo \\; /not/a/program"}), posix::split_exec_start("/bin/echo \\; /not/a/program"));
  EXPECT_EQ(v({"/bin/sh -c \"a ; b\" ';'"}), posix::split_exec_start("/bin/sh -c \"a ; b\" ';'"));
  EXPECT_EQ(v({"/bin/sh -c \"say \\\" ; x\""}), posix::split_exec_start("/bin/sh -c \"say \\\" ; x\""));
  EXPECT_EQ(v(), posix::split_exec_start("  "));
}

TEST(check_file_security_unix, every_command_of_a_semicolon_separated_exec_start_is_returned) {
  const scratch_dir dirs;
  const std::string lib = (dirs.root / "lib").string();
  dirs.file("lib/setup.service", 0644, "[Service]\nType=oneshot\nExecStart=/usr/bin/true ; -/opt/app/run.sh --now ; \\\n  /opt/app/last\n");

  std::string error;
  const std::vector<posix::unit_command> programs = posix::unit_programs({lib}, {}, "setup", error);
  ASSERT_EQ(3u, programs.size()) << error;
  EXPECT_EQ("/usr/bin/true", programs[0].program);
  EXPECT_EQ("/opt/app/run.sh", programs[1].program);
  EXPECT_EQ("/opt/app/last", programs[2].program);
}

TEST(check_file_security_unix, a_program_named_without_a_path_is_looked_up_like_systemd_does) {
  const scratch_dir dirs;
  const std::string sbin = (dirs.root / "sbin").string(), bin = (dirs.root / "bin").string();
  dirs.file("bin/python3", 0755);
  dirs.file("bin/both", 0755);
  dirs.file("sbin/both", 0755);

  std::string error;
  EXPECT_EQ("/usr/sbin/sshd", posix::resolve_program("/usr/sbin/sshd", {sbin, bin}, error));
  EXPECT_EQ(bin + "/python3", posix::resolve_program("python3", {sbin, bin}, error));
  EXPECT_EQ(sbin + "/both", posix::resolve_program("both", {sbin, bin}, error));  // first directory wins
  EXPECT_EQ("", error);

  EXPECT_EQ("", posix::resolve_program("no-such-tool", {sbin, bin}, error));
  EXPECT_EQ("program 'no-such-tool' is not on systemd's search path", error);
  EXPECT_EQ("", posix::resolve_program("bin/python3", {sbin, bin}, error));
  EXPECT_EQ("program 'bin/python3' is not an absolute path", error);
  // Nothing here can expand these, and a guess would vouch for the wrong file.
  for (const char *unknown : {"%h/bin/app", "${BIN}", "$BIN", "/opt/%i/run"}) {
    EXPECT_EQ("", posix::resolve_program(unknown, {sbin, bin}, error));
    EXPECT_NE(std::string::npos, error.find("only systemd can expand")) << unknown << ": " << error;
  }
}

TEST(check_file_security_unix, a_command_that_cannot_be_resolved_is_reported_next_to_those_that_can) {
  const scratch_dir dirs;
  const std::string lib = (dirs.root / "lib").string(), bin = (dirs.root / "bin").string();
  dirs.file("bin/python3", 0755);
  dirs.file("lib/app.service", 0644, "[Service]\nExecStart=python3 app.py\nExecStart=%h/bin/app\nExecStart=/usr/bin/real\n");

  std::string error;
  const std::vector<posix::unit_command> programs = posix::unit_programs({lib}, {bin}, "app", error);
  ASSERT_EQ(3u, programs.size()) << error;
  EXPECT_EQ(bin + "/python3", programs[0].program);
  EXPECT_EQ("", programs[0].error);
  EXPECT_EQ("", programs[1].program);
  EXPECT_EQ("Service app: program '%h/bin/app' holds a specifier or variable only systemd can expand", programs[1].error);
  EXPECT_EQ("/usr/bin/real", programs[2].program);
}

TEST(check_file_security_unix, a_masked_unit_does_not_resolve_to_the_copy_it_hides) {
  const scratch_dir dirs;
  const std::string etc = (dirs.root / "etc").string(), lib = (dirs.root / "lib").string();
  dirs.file("lib/app.service", 0644, "[Service]\nExecStart=/usr/bin/app\n");
  dirs.file("lib/quiet.service", 0644, "[Service]\nExecStart=/usr/bin/quiet\n");
  boost::filesystem::create_directories(etc);
  ASSERT_EQ(0, ::symlink("/dev/null", (etc + "/app.service").c_str()));  // systemctl mask
  dirs.file("etc/quiet.service", 0644, "");                              // an empty file masks too

  std::string error;
  EXPECT_EQ("", first_program({etc, lib}, "app", error));
  EXPECT_EQ("Service app is masked", error);
  EXPECT_EQ("", first_program({etc, lib}, "quiet", error));
  EXPECT_EQ("Service quiet is masked", error);
  // An alias link to a real unit file is followed as before.
  ASSERT_EQ(0, ::symlink((lib + "/app.service").c_str(), (etc + "/alias.service").c_str()));
  EXPECT_EQ("/usr/bin/app", first_program({etc, lib}, "alias", error)) << error;
}

// ── inspect() against real files ─────────────────────────────────────────────

TEST(check_file_security_unix, inspect_reads_owner_mode_and_metadata) {
  const scratch_dir dir;
  filter_obj obj;
  obj.path = dir.file("data.bin", 0640, "12345");
  std::vector<ace> aces;
  file_security_source::inspect(obj, aces);

  EXPECT_EQ(1, obj.get_exists());
  EXPECT_EQ(1, obj.get_readable());
  EXPECT_EQ(0, obj.get_is_dir());
  EXPECT_EQ(me, obj.get_owner_sid());
  EXPECT_FALSE(obj.get_owner().empty());
  EXPECT_FALSE(obj.get_group().empty());
  EXPECT_EQ("0640", obj.get_mode());
  EXPECT_EQ("", obj.get_sddl());
  EXPECT_EQ(5, obj.get_size());
  EXPECT_GT(obj.get_written(), 0);
  EXPECT_EQ(0, obj.get_setuid());
  ASSERT_EQ(3u, aces.size());
  EXPECT_EQ("uid:" + me, aces[0].sid);
}

TEST(check_file_security_unix, inspect_reports_the_special_bits) {
  const scratch_dir dir;
  filter_obj obj;
  obj.path = dir.file("tool", 06755);
  std::vector<ace> aces;
  file_security_source::inspect(obj, aces);

  EXPECT_EQ("6755", obj.get_mode());
  EXPECT_EQ(1, obj.get_setuid());
  EXPECT_EQ(1, obj.get_setgid());
  EXPECT_EQ(0, obj.get_sticky());
}

TEST(check_file_security_unix, inspect_reports_a_missing_path_without_an_error) {
  filter_obj obj;
  obj.path = "/nscp-no-such-dir-zzz/file";
  std::vector<ace> aces;
  file_security_source::inspect(obj, aces);

  EXPECT_EQ(0, obj.get_exists());
  EXPECT_EQ("", obj.get_error());
  EXPECT_EQ("does not exist", obj.get_state());
}

// ── The command, end to end ──────────────────────────────────────────────────

TEST(check_file_security_unix, command_is_critical_for_a_world_writable_file) {
  const scratch_dir dir;
  // 0606, not 0666: the group class would be named as a writer too unless the
  // tests happen to run with the root group (as they do in a build container).
  const result r = run({"path=" + dir.file("open.conf", 0606), "expected-owner=" + me});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code);
  EXPECT_NE(std::string::npos, r.text.find("world writable by other")) << r.text;
}

TEST(check_file_security_unix, command_names_every_unexpected_writer_of_a_world_writable_file) {
  const scratch_dir dir;
  const std::string file = dir.file("open.conf", 0666);
  const std::string gid = std::to_string(static_cast<unsigned long>(::getgid()));

  // Root's own group is the system and is never named; any other group is.
  const result r = run({"path=" + file, "expected-owner=" + me});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code);
  if (::getgid() == 0)
    EXPECT_NE(std::string::npos, r.text.find("world writable by other")) << r.text;
  else
    EXPECT_NE(std::string::npos, r.text.find(", other")) << r.text;

  // Allow-listing "other" alone leaves a non-root group as a plain warning.
  const result other = run({"path=" + file, "expected-owner=" + me, "allow-write=other"});
  EXPECT_EQ(::getgid() == 0 ? PB::Common::ResultCode::OK : PB::Common::ResultCode::WARNING, other.code) << other.text;
  EXPECT_EQ(std::string::npos, other.text.find("world writable")) << other.text;

  const result both = run({"path=" + file, "expected-owner=" + me, "allow-write=other", "allow-write=gid:" + gid});
  EXPECT_EQ(PB::Common::ResultCode::OK, both.code) << both.text;
}

TEST(check_file_security_unix, command_is_ok_for_a_private_file_of_the_expected_owner) {
  const scratch_dir dir;
  const result r = run({"path=" + dir.file("private.conf", 0600), "expected-owner=" + me});
  EXPECT_EQ(PB::Common::ResultCode::OK, r.code) << r.text;
  EXPECT_NE(std::string::npos, r.text.find("mode 0600, no unexpected write access")) << r.text;
}

TEST(check_file_security_unix, command_is_critical_for_an_unexpected_owner_or_group) {
  const scratch_dir dir;
  const std::string file = dir.file("owned.conf", 0600);

  const result owner = run({"path=" + file, "expected-owner=nscp-no-such-user-zzz"});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, owner.code);
  EXPECT_NE(std::string::npos, owner.text.find("unexpected owner")) << owner.text;

  const result group = run({"path=" + file, "expected-owner=" + me, "expected-group=nscp-no-such-group-zzz"});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, group.code);
  EXPECT_NE(std::string::npos, group.text.find("unexpected group")) << group.text;
}

TEST(check_file_security_unix, command_can_alert_on_the_mode_itself) {
  const scratch_dir dir;
  const std::string file = dir.file("key.pem", 0644);
  const std::vector<std::string> common = {"path=" + file, "warning=none", "top-syntax=${status}: ${list}", "detail-syntax=${mode}"};

  std::vector<std::string> strict = common;
  strict.push_back("critical=mode != '0600'");
  const result bad = run(strict);
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, bad.code) << bad.text;
  EXPECT_NE(std::string::npos, bad.text.find("0644")) << bad.text;

  std::vector<std::string> matching = common;
  matching.push_back("critical=mode != '0644'");
  EXPECT_EQ(PB::Common::ResultCode::OK, run(matching).code);
}

TEST(check_file_security_unix, command_walks_a_tree_and_finds_the_bad_file_inside) {
  const scratch_dir dir;
  dir.file("conf/a.conf", 0600);
  dir.file("conf/sub/b.conf", 0602);
  const std::string root = (dir.root / "conf").string();
  ASSERT_EQ(0, ::chmod(root.c_str(), 0700));
  ASSERT_EQ(0, ::chmod((dir.root / "conf" / "sub").string().c_str(), 0700));
  const std::vector<std::string> common = {"path=" + root, "expected-owner=" + me, "top-syntax=${status}: ${count} checked, ${problem_list}"};

  // Without max-depth only the directory itself is looked at.
  const result shallow = run(common);
  EXPECT_EQ(PB::Common::ResultCode::OK, shallow.code) << shallow.text;

  std::vector<std::string> one = common;
  one.push_back("max-depth=1");
  EXPECT_EQ(PB::Common::ResultCode::OK, run(one).code);

  std::vector<std::string> deep = common;
  deep.push_back("max-depth=2");
  const result found = run(deep);
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, found.code) << found.text;
  EXPECT_NE(std::string::npos, found.text.find("4 checked")) << found.text;
  EXPECT_NE(std::string::npos, found.text.find("b.conf: world writable by other")) << found.text;
  EXPECT_EQ(std::string::npos, found.text.find("a.conf")) << found.text;
}

TEST(check_file_security_unix, a_symlink_is_followed_when_named_and_skipped_inside_a_tree) {
  const scratch_dir dir;
  const std::string target = dir.file("outside/target.conf", 0606, "12345");
  dir.file("tree/a.conf", 0600);
  const std::string root = (dir.root / "tree").string();
  ASSERT_EQ(0, ::chmod(root.c_str(), 0700));
  ASSERT_EQ(0, ::symlink(target.c_str(), (dir.root / "tree" / "link.conf").string().c_str()));
  ASSERT_EQ(0, ::symlink((dir.root / "outside").string().c_str(), (dir.root / "tree" / "linkdir").string().c_str()));

  // Named by the caller: judged by what it leads to.
  const result named = run({"path=" + root + "/link.conf", "expected-owner=" + me, "top-syntax=${status}: ${list}", "detail-syntax=${mode} ${size} ${state}"});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, named.code) << named.text;
  EXPECT_NE(std::string::npos, named.text.find("0606 5 world writable by other")) << named.text;

  // Met inside a tree: neither inspected nor descended into.
  const result walked = run({"path=" + root, "expected-owner=" + me, "max-depth=5", "top-syntax=${list}", "ok-syntax=${list}", "detail-syntax=<${path}>"});
  EXPECT_EQ(PB::Common::ResultCode::OK, walked.code) << walked.text;
  EXPECT_EQ("<" + root + ">, <" + root + "/a.conf>", walked.text);
}

TEST(check_file_security_unix, a_directory_that_cannot_be_listed_is_a_finding) {
  if (::getuid() == 0) GTEST_SKIP() << "root lists any directory";
  const scratch_dir dir;
  dir.file("tree/locked/hidden.conf", 0666);
  const std::string root = (dir.root / "tree").string();
  const std::string locked = (dir.root / "tree" / "locked").string();
  ASSERT_EQ(0, ::chmod(root.c_str(), 0700));
  ASSERT_EQ(0, ::chmod(locked.c_str(), 0));

  const result walked = run({"path=" + root, "expected-owner=" + me, "max-depth=5", "top-syntax=${status}: ${count} checked, ${problem_list}"});
  // A path behind it cannot even be stat'ed, which is not "does not exist".
  const result behind = run({"path=" + locked + "/hidden.conf"});
  ASSERT_EQ(0, ::chmod(locked.c_str(), 0700));  // or the scratch tree cannot be removed

  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, walked.code) << walked.text;
  EXPECT_NE(std::string::npos, walked.text.find("2 checked")) << walked.text;
  EXPECT_NE(std::string::npos, walked.text.find("locked: security descriptor unreadable: cannot list directory")) << walked.text;

  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, behind.code) << behind.text;
  EXPECT_NE(std::string::npos, behind.text.find("Permission denied")) << behind.text;
  EXPECT_EQ(std::string::npos, behind.text.find("does not exist")) << behind.text;
}

TEST(check_file_security_unix, command_reports_a_sticky_world_writable_directory) {
  const scratch_dir dir;
  const std::string tmp = (dir.root / "tmp").string();
  boost::filesystem::create_directories(tmp);
  ASSERT_EQ(0, ::chmod(tmp.c_str(), 01777));

  const result r = run({"path=" + tmp, "expected-owner=" + me, "allow-write=gid:" + std::to_string(static_cast<unsigned long>(::getgid())),
                        "top-syntax=${status}: ${list}", "detail-syntax=${mode} sticky=${sticky} dir=${is_dir} acl=${has_acl} aces=${ace_count} ${unexpected}"});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code) << r.text;
  EXPECT_NE(std::string::npos, r.text.find("1777 sticky=1 dir=1 acl=0 aces=3 other")) << r.text;
}

TEST(check_file_security_unix, command_checks_every_path_when_file_and_path_are_mixed) {
  const scratch_dir dir;
  const std::string a = dir.file("a.conf", 0600), b = dir.file("b.conf", 0600), c = dir.file("c.conf", 0606);
  const result r = run({"file=" + c, "path=" + a, "file=" + b, "expected-owner=" + me, "top-syntax=${status}: ${count} checked, ${problem_list}"});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code) << r.text;
  EXPECT_NE(std::string::npos, r.text.find("3 checked")) << r.text;
  EXPECT_NE(std::string::npos, r.text.find("c.conf: world writable by other")) << r.text;
}

TEST(check_file_security_unix, the_walk_stops_at_its_limit) {
  const scratch_dir dir;
  for (int i = 0; i < 12; ++i) dir.file("tree/sub/f" + std::to_string(i), 0600);
  const std::string root = (dir.root / "tree").string();

  std::vector<std::string> found;
  std::vector<std::pair<std::string, std::string>> failed;
  EXPECT_TRUE(file_security_filter::walk(root, 5, found, failed, 13));  // sub + 12 files
  EXPECT_EQ(13u, found.size());
  found.clear();
  EXPECT_FALSE(file_security_filter::walk(root, 5, found, failed, 12));
  EXPECT_LE(found.size(), 13u);
  found.clear();
  EXPECT_TRUE(file_security_filter::walk(root, 1, found, failed, 1));  // depth keeps it under
}

TEST(check_file_security_unix, command_matches_the_owner_name_exactly) {
  const scratch_dir dir;
  const std::string file = dir.file("private.conf", 0600);
  filter_obj probe;
  probe.path = file;
  std::vector<ace> aces;
  file_security_source::inspect(probe, aces);
  std::string shouted = probe.get_owner();
  for (char &c : shouted) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  if (shouted == probe.get_owner()) GTEST_SKIP() << "owner '" << shouted << "' has no letters to change the case of";

  EXPECT_EQ(PB::Common::ResultCode::OK, run({"path=" + file, "expected-owner=" + probe.get_owner()}).code);
  const result r = run({"path=" + file, "expected-owner=" + shouted});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code) << r.text;
  EXPECT_NE(std::string::npos, r.text.find("unexpected owner")) << r.text;
}

// ── [/settings/security] file access ─────────────────────────────────────────

TEST(check_file_security_unix, a_restricted_agent_inspects_only_what_is_allowed) {
  const scratch_dir dir;
  const std::string inside = dir.file("allowed/app.conf", 0600), outside = dir.file("secret/key.pem", 0600);
  const std::string allowed_dir = boost::filesystem::canonical(dir.root / "allowed").string();
  const check::access::path_policy access = allowing(allowed_dir);

  EXPECT_EQ(PB::Common::ResultCode::OK, run({"path=" + inside, "expected-owner=" + me}, access).code);
  EXPECT_EQ(PB::Common::ResultCode::OK, run({"path=" + allowed_dir, "max-depth=3", "expected-owner=" + me, "allow-write=gid:" + std::to_string(::getgid())}, access).code);

  for (const std::string &refused : {outside, (dir.root / "secret").string(), allowed_dir + "/../secret/key.pem", std::string("/")}) {
    const result r = run({"path=" + refused, "max-depth=3"}, access);
    EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, r.code) << refused << ": " << r.text;
    EXPECT_NE(std::string::npos, r.text.find("Refusing file")) << r.text;
    EXPECT_EQ(std::string::npos, r.text.find("mode 0600")) << r.text;
  }
  // One refused path refuses the call: nothing is said about the others.
  const result mixed = run({"path=" + inside, "file=" + outside}, access);
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, mixed.code) << mixed.text;
  EXPECT_EQ(std::string::npos, mixed.text.find("app.conf: owner")) << mixed.text;
}

TEST(check_file_security_unix, a_link_inside_an_allowed_directory_does_not_widen_it) {
  const scratch_dir dir;
  dir.file("allowed/app.conf", 0600);
  const std::string outside = dir.file("secret/key.pem", 0600);
  const std::string allowed_dir = boost::filesystem::canonical(dir.root / "allowed").string();
  ASSERT_EQ(0, ::symlink(outside.c_str(), (allowed_dir + "/link.pem").c_str()));
  ASSERT_EQ(0, ::symlink((dir.root / "secret").string().c_str(), (allowed_dir + "/linkdir").c_str()));
  const check::access::path_policy access = allowing(allowed_dir);

  // Named: resolved first, and what it resolves to is outside.
  for (const char *link : {"/link.pem", "/linkdir", "/linkdir/key.pem"}) {
    const result r = run({"path=" + allowed_dir + link}, access);
    EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, r.code) << link << ": " << r.text;
    EXPECT_NE(std::string::npos, r.text.find("Refusing file")) << r.text;
  }
  // Walked: links are skipped, so the tree stays what was allowed.
  const result walked = run({"path=" + allowed_dir, "max-depth=5", "warning=none", "critical=none", "top-syntax=${list}", "ok-syntax=${list}", "detail-syntax=<${path}>"}, access);
  EXPECT_EQ("<" + allowed_dir + ">, <" + allowed_dir + "/app.conf>", walked.text);
}

TEST(check_file_security_unix, a_wildcard_entry_allows_a_directory_but_not_a_walk_into_it) {
  const scratch_dir dir;
  dir.file("srv/app/conf/key.pem", 0600);
  const std::string srv = boost::filesystem::canonical(dir.root / "srv").string();
  const std::string gid = "allow-write=gid:" + std::to_string(static_cast<unsigned long>(::getgid()));
  const std::vector<std::string> quiet = {"warning=none", "critical=none", "top-syntax=${list}", "ok-syntax=${list}", "detail-syntax=<${path}>"};
  const auto with = [&quiet](std::vector<std::string> args) {
    args.insert(args.end(), quiet.begin(), quiet.end());
    return args;
  };

  // <srv>/* accepts <srv>/app and nothing inside it.
  const check::access::path_policy one_level = allowing(srv + "/*");
  EXPECT_EQ("<" + srv + "/app>", run(with({"path=" + srv + "/app"}), one_level).text);  // the directory itself
  const result walked = run(with({"path=" + srv + "/app", "max-depth=9"}), one_level);
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, walked.code) << walked.text;
  EXPECT_NE(std::string::npos, walked.text.find("Refusing to look inside")) << walked.text;
  EXPECT_EQ(std::string::npos, walked.text.find("key.pem")) << walked.text;

  // <srv>/** and the directory itself both say "and everything beneath".
  for (const std::string &list : {srv + "/**", srv}) {
    const result r = run(with({"path=" + srv + "/app", "max-depth=9"}), allowing(list));
    EXPECT_EQ(PB::Common::ResultCode::OK, r.code) << list << ": " << r.text;
    EXPECT_NE(std::string::npos, r.text.find("key.pem>")) << r.text;
  }
}

TEST(check_file_security_unix, a_predefined_name_is_the_path_it_stands_for) {
  const scratch_dir dir;
  const std::string file = dir.file("app.conf", 0606);
  check::access::path_policy access = unrestricted();
  access.set_mode("predefined");
  access.add_predefined("appconf", file);

  const result named = run({"path=appconf", "expected-owner=" + me}, access);
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, named.code) << named.text;
  EXPECT_NE(std::string::npos, named.text.find("app.conf: world writable by other")) << named.text;
  // The same file by its path is not a name.
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, run({"path=" + file}, access).code);
}

TEST(check_file_security_unix, a_restricted_agent_refuses_a_service_whose_program_is_outside) {
  // No unit of this name exists, so it stays a finding in any mode...
  const check::access::path_policy nothing = allowing("/nscp-no-such-dir-zzz");
  const result missing = run({"service=nscp-no-such-unit-zzz"}, nothing);
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, missing.code) << missing.text;
  EXPECT_NE(std::string::npos, missing.text.find("Service not found")) << missing.text;

  // ...while a real one resolves to a program, which has to be allowed.
  const std::vector<file_security_source::service_target> real = file_security_source::service_binaries("systemd-journald");
  if (real.empty() || !real.front().error.empty()) GTEST_SKIP() << "no systemd-journald unit on this host";
  const result refused = run({"service=systemd-journald"}, nothing);
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, refused.code) << refused.text;
  EXPECT_NE(std::string::npos, refused.text.find("Refusing service 'systemd-journald'")) << refused.text;
  EXPECT_EQ(std::string::npos, refused.text.find(real.front().path)) << refused.text;  // the path is not handed back

  const std::string program_dir = boost::filesystem::canonical(real.front().path).parent_path().string();
  const result allowed = run({"service=systemd-journald", "warning=none", "critical=none"}, allowing(program_dir));
  EXPECT_EQ(PB::Common::ResultCode::OK, allowed.code) << allowed.text;
}

TEST(check_file_security_unix, command_is_unknown_when_the_filter_leaves_nothing) {
  const scratch_dir dir;
  const result r = run({"path=" + dir.file("private.conf", 0600), "filter=path = 'no-such-path'"});
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, r.code) << r.text;
  EXPECT_NE(std::string::npos, r.text.find("No paths checked")) << r.text;
}

#ifdef __linux__
// ── Real POSIX ACLs, read back through the extended attribute ────────────────

TEST(check_file_security_unix, inspect_reads_a_real_access_acl) {
  const scratch_dir dir;
  filter_obj obj;
  obj.path = dir.file("shared.conf", 0640);
  // setfacl -m u:4242:rw -m g:4343:rwx with a mask of rw-: the named group
  // loses its x to the mask and the group mode bits turn into that mask.
  if (!set_acl(obj.path, false,
               {{posix::tag_user_obj, 6, 0xffffffff},
                {posix::tag_user, 6, 4242},
                {posix::tag_group_obj, 4, 0xffffffff},
                {posix::tag_group, 7, 4343},
                {posix::tag_mask, 6, 0xffffffff},
                {posix::tag_other, 0, 0xffffffff}}))
    GTEST_SKIP() << "cannot set a POSIX ACL under " << dir.root.string() << ": " << std::strerror(errno);

  std::vector<ace> aces;
  file_security_source::inspect(obj, aces);
  EXPECT_EQ(1, obj.get_readable()) << obj.get_error();
  EXPECT_EQ(1, obj.get_has_acl());
  EXPECT_EQ("0660", obj.get_mode());  // what `ls -l` shows: the mask, not the group
  ASSERT_EQ(5u, aces.size());
  EXPECT_EQ("uid:4242", aces[1].sid);
  EXPECT_EQ("rw-", aces[1].rights);
  EXPECT_EQ("r--", aces[2].rights);  // the owning group, from the ACL
  EXPECT_EQ("gid:4343", aces[3].sid);
  EXPECT_EQ("rw-", aces[3].rights);
}

TEST(check_file_security_unix, command_finds_a_named_acl_user_behind_a_harmless_mode) {
  const scratch_dir dir;
  const std::string file = dir.file("shared.conf", 0640);
  if (!set_acl(file, false,
               {{posix::tag_user_obj, 6, 0xffffffff},
                {posix::tag_user, 6, 4242},
                {posix::tag_group_obj, 4, 0xffffffff},
                {posix::tag_mask, 6, 0xffffffff},
                {posix::tag_other, 0, 0xffffffff}}))
    GTEST_SKIP() << "cannot set a POSIX ACL under " << dir.root.string() << ": " << std::strerror(errno);

  const result r = run({"path=" + file, "expected-owner=" + me});
  EXPECT_EQ(PB::Common::ResultCode::WARNING, r.code) << r.text;
  EXPECT_NE(std::string::npos, r.text.find("shared.conf: writable by user:4242")) << r.text;

  EXPECT_EQ(PB::Common::ResultCode::OK, run({"path=" + file, "expected-owner=" + me, "allow-write=uid:4242"}).code);
  const result flagged = run({"path=" + file, "warning=none", "critical=has_acl = 1", "top-syntax=${status}: ${list}", "detail-syntax=${dacl}"});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, flagged.code) << flagged.text;
  EXPECT_NE(std::string::npos, flagged.text.find("user:4242(rw-), group:")) << flagged.text;
}

TEST(check_file_security_unix, command_judges_a_real_default_acl_on_a_directory) {
  const scratch_dir dir;
  const std::string drop = (dir.root / "drop").string();
  boost::filesystem::create_directories(drop);
  ASSERT_EQ(0, ::chmod(drop.c_str(), 0700));
  // setfacl -d -m o::rwx: the directory itself is private, what is created in
  // it is not.
  if (!set_acl(drop, true,
               {{posix::tag_user_obj, 7, 0xffffffff}, {posix::tag_group_obj, 0, 0xffffffff}, {posix::tag_other, 7, 0xffffffff}}))
    GTEST_SKIP() << "cannot set a POSIX ACL under " << dir.root.string() << ": " << std::strerror(errno);

  const result r = run({"path=" + drop, "expected-owner=" + me});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code) << r.text;
  EXPECT_NE(std::string::npos, r.text.find("world writable by default:other")) << r.text;
}
#endif

TEST(check_file_security_unix, command_reports_a_service_that_does_not_exist) {
  const result r = run({"service=nscp-no-such-unit-zzz"});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code);
  EXPECT_NE(std::string::npos, r.text.find("Service not found: nscp-no-such-unit-zzz")) << r.text;
}

TEST(check_file_security_unix, command_requires_something_to_inspect) {
  const result r = run({});
  EXPECT_NE(std::string::npos, r.text.find("No path specified")) << r.text;
}
