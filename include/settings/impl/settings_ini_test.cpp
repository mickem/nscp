// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <settings/impl/settings_ini.hpp>
#include <settings/test_helpers.hpp>

using settings_test::mock_settings_core;
using settings_test::temp_dir;
using settings_test::write_file;

namespace {

// Build an "ini:///<absolute path>" context.  We want exactly three slashes
// after the colon so that net::parse leaves host empty and assigns the
// absolute path to url_.path.  generic_string() includes a leading '/' on
// POSIX but not on Windows ("C:/..."), so strip it before concatenating.
std::string ini_context(const boost::filesystem::path &p) {
  std::string s = p.generic_string();
  if (!s.empty() && s.front() == '/') s.erase(0, 1);
  return "ini:///" + s;
}

// A core that can actually create child instances, so the include-vs-local
// distinction below can be exercised. mock_settings_core returns null by
// design and leaves that for tests that need children to supply.
class ini_child_core : public mock_settings_core {
 public:
  settings::instance_raw_ptr create_instance(std::string alias, std::string context) override {
    return settings::instance_raw_ptr(new settings::INISettings(this, alias, context));
  }
};

}  // namespace

TEST(settings_ini, type_is_ini) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  EXPECT_EQ(s.get_type(), "ini");
}

TEST(settings_ini, supports_updates) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  EXPECT_TRUE(s.supports_updates());
}

TEST(settings_ini, get_real_string_reads_existing_key) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  auto v = s.get_real_string({"/foo", "bar"});
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "baz");
}

TEST(settings_ini, get_real_string_missing_key_returns_empty) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  EXPECT_FALSE(s.get_real_string({"/foo", "missing"}).has_value());
  EXPECT_FALSE(s.get_real_string({"/missing", "bar"}).has_value());
}

TEST(settings_ini, has_real_key_distinguishes_present_and_absent) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  EXPECT_TRUE(s.has_real_key({"/foo", "bar"}));
  EXPECT_FALSE(s.has_real_key({"/foo", "missing"}));
}

TEST(settings_ini, has_real_path_true_only_for_existing_section) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  EXPECT_TRUE(s.has_real_path("/foo"));
  EXPECT_FALSE(s.has_real_path("/missing"));
}

TEST(settings_ini, get_real_keys_lists_section_keys) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/foo]\na=1\nb=2\nc=3\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  settings::INISettings::string_list keys;
  s.get_real_keys("/foo", keys);
  EXPECT_EQ(keys.size(), 3u);
}

TEST(settings_ini, get_real_sections_lists_root_sections) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/alpha]\nx=1\n[/beta]\ny=2\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  settings::INISettings::string_list sections;
  s.get_real_sections("", sections);
  // /includes is auto-registered by load_data() but not added to the file.
  EXPECT_GE(sections.size(), 2u);
  EXPECT_NE(std::find(sections.begin(), sections.end(), "/alpha"), sections.end());
  EXPECT_NE(std::find(sections.begin(), sections.end(), "/beta"), sections.end());
}

TEST(settings_ini, set_real_value_persists_after_save) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "");
  mock_settings_core core;
  {
    settings::INISettings s(&core, "test", ini_context(file));
    s.set_real_value({"/section", "key"}, settings::settings_interface_impl::conainer(std::string("hello"), /*dirty=*/true));
    s.save(false);
  }
  // Re-open the file in a fresh instance to verify the value round-trips.
  settings::INISettings reloaded(&core, "test", ini_context(file));
  auto v = reloaded.get_real_string({"/section", "key"});
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "hello");
}

TEST(settings_ini, set_real_value_skips_when_not_dirty) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/section]\nkey=original\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  // Non-dirty container: set_real_value short-circuits, value should be unchanged.
  s.set_real_value({"/section", "key"}, settings::settings_interface_impl::conainer(std::string("ignored"), /*dirty=*/false));
  auto v = s.get_real_string({"/section", "key"});
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "original");
}

TEST(settings_ini, remove_real_value_drops_key) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/section]\nk1=v1\nk2=v2\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  ASSERT_TRUE(s.has_real_key({"/section", "k1"}));
  s.remove_real_value({"/section", "k1"});
  EXPECT_FALSE(s.has_real_key({"/section", "k1"}));
  EXPECT_TRUE(s.has_real_key({"/section", "k2"}));
}

TEST(settings_ini, remove_real_path_drops_section) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/section]\nk=v\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  ASSERT_TRUE(s.has_real_path("/section"));
  s.remove_real_path("/section");
  EXPECT_FALSE(s.has_real_path("/section"));
}

TEST(settings_ini, missing_file_does_not_throw_on_construct) {
  temp_dir dir;
  // Note: file does not exist on disk.
  auto file = dir.file("does_not_exist.ini");
  mock_settings_core core;
  EXPECT_NO_THROW(settings::INISettings(&core, "test", ini_context(file)));
}

TEST(settings_ini, save_writes_value_to_file) {
  // INISettings::get_file_name() resolves a context's absolute path via a
  // substr(1) trick that depends on the file (or its parent) already existing.
  // For non-existent absolute paths on Windows, the leading "/" before the
  // drive letter ("/C:/...") stays and SaveFile fails with ERROR_INVALID_NAME.
  // Production NSCP avoids this by always pointing at an existing file or
  // using ${exe-path}-relative contexts; we mirror that by pre-creating the
  // target file as empty.
  temp_dir dir;
  auto file = dir.file("new.ini");
  settings_test::write_file(file, "");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_real_value({"/section", "key"}, settings::settings_interface_impl::conainer(std::string("v"), true));
  s.save(false);
  ASSERT_TRUE(boost::filesystem::exists(file));
  const std::string content = settings_test::read_file(file);
  EXPECT_NE(content.find("key"), std::string::npos);
  EXPECT_NE(content.find("v"), std::string::npos);
}

TEST(settings_ini, ensure_exists_does_not_throw_on_existing_file) {
  temp_dir dir;
  auto file = dir.file("ensure.ini");
  settings_test::write_file(file, "");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  EXPECT_NO_THROW(s.ensure_exists());
  EXPECT_TRUE(boost::filesystem::exists(file));
}

TEST(settings_ini, inventory_lists_sections_and_keys_in_file_order) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "orphan=1\n[/z]\nb=1\na=2\n[settings/no slash]\nk=v\n[/a]\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  settings::inventory inv;
  s.get_inventory(inv);
  ASSERT_EQ(inv.size(), 4u);
  auto it = inv.begin();
  EXPECT_EQ(it->path, "");
  EXPECT_EQ(it->keys, std::list<std::string>({"orphan"}));
  ++it;
  EXPECT_EQ(it->path, "/z");
  EXPECT_EQ(it->keys, std::list<std::string>({"b", "a"}));
  ++it;
  EXPECT_EQ(it->path, "settings/no slash");
  ++it;
  EXPECT_EQ(it->path, "/a");
  EXPECT_TRUE(it->keys.empty());
  EXPECT_NE(it->source.find("a.ini"), std::string::npos) << it->source;
}

TEST(settings_ini, inventory_without_orphan_keys_has_no_unnamed_section) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "; comment only\n[/a]\nk=v\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  settings::inventory inv;
  s.get_inventory(inv);
  ASSERT_EQ(inv.size(), 1u);
  EXPECT_EQ(inv.front().path, "/a");
}

TEST(settings_ini, context_exists_for_real_file) {
  temp_dir dir;
  auto file = dir.file("real.ini");
  write_file(file, "");
  mock_settings_core core;
  EXPECT_TRUE(settings::INISettings::context_exists(&core, ini_context(file)));
}

TEST(settings_ini, context_exists_false_for_missing_file) {
  temp_dir dir;
  auto file = dir.file("nope.ini");
  mock_settings_core core;
  EXPECT_FALSE(settings::INISettings::context_exists(&core, ini_context(file)));
}

// Issue #205: nscp settings --sort writes the INI store with sections (and
// keys within each section) sorted alphabetically. [/modules] is pinned as
// the first section.
TEST(settings_ini, save_sorted_orders_sections_and_keys) {
  temp_dir dir;
  auto file = dir.file("sort.ini");
  write_file(file,
             "[/zeta]\n"
             "y_key = y_val\n"
             "a_key = a_val\n"
             "\n"
             "[/alpha]\n"
             "b = 2\n"
             "a = 1\n"
             "\n"
             "[/modules]\n"
             "PluginA = enabled\n"
             "PluginB = enabled\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save_sorted();

  std::ifstream in(file.string());
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

  const auto pos_modules = content.find("[/modules]");
  const auto pos_alpha = content.find("[/alpha]");
  const auto pos_zeta = content.find("[/zeta]");
  ASSERT_NE(pos_modules, std::string::npos);
  ASSERT_NE(pos_alpha, std::string::npos);
  ASSERT_NE(pos_zeta, std::string::npos);
  EXPECT_LT(pos_modules, pos_alpha);
  EXPECT_LT(pos_alpha, pos_zeta);

  const auto alpha_block = content.substr(pos_alpha, pos_zeta - pos_alpha);
  EXPECT_LT(alpha_block.find("a ="), alpha_block.find("b ="));
  const auto zeta_block = content.substr(pos_zeta);
  EXPECT_LT(zeta_block.find("a_key"), zeta_block.find("y_key"));
}

TEST(settings_ini, save_sorted_preserves_values) {
  temp_dir dir;
  auto file = dir.file("sort_values.ini");
  write_file(file, "[/section]\nkey = my_value\nother = 42\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save_sorted();

  std::ifstream in(file.string());
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_NE(content.find("my_value"), std::string::npos);
  EXPECT_NE(content.find("42"), std::string::npos);
}

// Probe: does plain save() roundtrip twice? If this passes but
// save_sorted_is_idempotent fails, the bug is specific to save_sorted's
// reload-after-write sequence on Windows (issue noted in review).
TEST(settings_ini, save_twice_works) {
  temp_dir dir;
  auto file = dir.file("save_twice.ini");
  write_file(file, "[/section]\nk = v\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save(true);
  EXPECT_NO_THROW(s.save(true));
}

// KNOWN BUG (#205 follow-up): on Windows, calling save_sorted() twice on the
// same file raises "the file is used by another process". The reload at the
// end of save_sorted (ini.Reset / load_data) leaves enough state that the
// next sorted-save's fopen("wb") cannot acquire the file.  Plain save() is
// idempotent (see save_twice_works above), so the regression is specific to
// save_sorted's reload step.  Re-enable once the reload no longer races with
// the next SaveFile (e.g. by sorting in-place into the live `ini` instead of
// emitting + reloading).
TEST(settings_ini, DISABLED_save_sorted_is_idempotent) {
  temp_dir dir;
  auto file = dir.file("sort_idem.ini");
  write_file(file,
             "[/zeta]\ny = 2\na = 1\n"
             "[/alpha]\nb = 2\na = 1\n"
             "[/modules]\nb = enabled\na = enabled\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save_sorted();
  std::ifstream in1(file.string());
  std::string first((std::istreambuf_iterator<char>(in1)), std::istreambuf_iterator<char>());
  s.save_sorted();
  std::ifstream in2(file.string());
  std::string second((std::istreambuf_iterator<char>(in2)), std::istreambuf_iterator<char>());
  EXPECT_EQ(first, second);
}

// /modules pinning is opt-in; if the user has no /modules section the rest
// of the file should sort as plain alphabetical.
TEST(settings_ini, save_sorted_without_modules_section) {
  temp_dir dir;
  auto file = dir.file("sort_no_modules.ini");
  write_file(file, "[/zeta]\nk = v\n[/alpha]\nk = v\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save_sorted();

  std::ifstream in(file.string());
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const auto pos_alpha = content.find("[/alpha]");
  const auto pos_zeta = content.find("[/zeta]");
  ASSERT_NE(pos_alpha, std::string::npos);
  ASSERT_NE(pos_zeta, std::string::npos);
  EXPECT_LT(pos_alpha, pos_zeta);
}

// Empty section (header without keys) should survive the sort. CSimpleIni
// keeps the header as long as SetValue(section, NULL, NULL, ...) is called.
TEST(settings_ini, save_sorted_keeps_empty_sections) {
  temp_dir dir;
  auto file = dir.file("sort_empty.ini");
  write_file(file,
             "[/empty]\n"
             "[/non_empty]\nk = v\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save_sorted();

  std::ifstream in(file.string());
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_NE(content.find("[/empty]"), std::string::npos);
  EXPECT_NE(content.find("[/non_empty]"), std::string::npos);
}

// Documents the current behaviour for case-different /Modules header: the
// pin uses an exact wide-string compare against L"/modules", so a section
// written as `[/Modules]` is NOT recognised as the modules section and gets
// sorted into its alphabetical slot. This test fails if the comparison is
// later made case-insensitive (which would be safer).
TEST(settings_ini, save_sorted_modules_pin_is_case_sensitive) {
  temp_dir dir;
  auto file = dir.file("sort_modules_case.ini");
  write_file(file,
             "[/aaa]\nk = v\n"
             "[/Modules]\nFoo = enabled\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save_sorted();

  std::ifstream in(file.string());
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const auto pos_aaa = content.find("[/aaa]");
  const auto pos_modules = content.find("[/Modules]");
  ASSERT_NE(pos_aaa, std::string::npos);
  ASSERT_NE(pos_modules, std::string::npos);
  // Without case-insensitive pinning, /Modules sorts after /aaa.
  EXPECT_LT(pos_aaa, pos_modules);
}

// Comments on individual keys should round-trip through the sort. CSimpleIni
// stores per-key comments and we forward them on re-insertion.
TEST(settings_ini, save_sorted_preserves_key_comments) {
  temp_dir dir;
  auto file = dir.file("sort_comments.ini");
  write_file(file,
             "[/section]\n"
             "; this is a comment for key a\n"
             "a = 1\n"
             "b = 2\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save_sorted();

  std::ifstream in(file.string());
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_NE(content.find("this is a comment for key a"), std::string::npos);
}

// Sorting a file that is already sorted must leave it sorted (and equal to
// the same input, modulo CSimpleIni's canonical formatting).
TEST(settings_ini, save_sorted_already_sorted_input) {
  temp_dir dir;
  auto file = dir.file("sort_sorted.ini");
  write_file(file,
             "[/modules]\na = enabled\nb = enabled\n"
             "[/alpha]\na = 1\nb = 2\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.save_sorted();

  std::ifstream in(file.string());
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const auto pos_modules = content.find("[/modules]");
  const auto pos_alpha = content.find("[/alpha]");
  ASSERT_NE(pos_modules, std::string::npos);
  ASSERT_NE(pos_alpha, std::string::npos);
  EXPECT_LT(pos_modules, pos_alpha);
  const auto block = content.substr(pos_alpha);
  EXPECT_LT(block.find("a ="), block.find("b ="));
}

// ---------------------------------------------------------------------------
// UTF-8 / Unicode conversion coverage.
//
// Production always runs the INI store in UTF-8 mode: load_data() calls
// SetUnicode(), and CSimpleIni is the wchar_t CSimpleIniW variant on every
// platform (-D_UNICODE is set globally in the top-level CMakeLists). Values
// are held internally as wchar_t, so a value only crosses the SI_CONVERTER
// boundary at file I/O - twice over a save+reload round trip:
//   set_real_value + save -> ConvertToStore   (wchar_t -> UTF-8 bytes on disk)
//   reopen + load          -> ConvertFromStore (UTF-8 bytes -> wchar_t)
// The converter that actually runs is platform-specific (SI_CONVERT_WIN32 on
// Windows, SI_CONVERT_GENERIC backed by str/utf8.cpp elsewhere), so these
// tests cover whichever one is compiled. Every other settings test uses pure
// ASCII, which round-trips identically through all converters and never
// exercises the multi-byte path - so a save+reload here is required, an
// in-memory set->get would bypass the converter entirely.
//
// Byte sequences are written with explicit \x escapes so the test does not
// depend on the source-file encoding or a compiler /utf-8 flag:
//   U+00E9  e-acute -> C3 A9          Latin-1 accent
//   U+65E5  CJK     -> E6 97 A5
//   U+672C  CJK     -> E6 9C AC
//   U+0439  Cyrillic-> D0 B9
//   U+1F600 emoji   -> F0 9F 98 80    outside the BMP; surrogate pair on Windows
namespace {
const std::string kUtf8Latin = "caf\xC3\xA9";                                                      // cafe-acute
const std::string kUtf8Cjk = "\xE6\x97\xA5\xE6\x9C\xAC";                                           // two CJK chars
const std::string kUtf8Mixed = "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC \xD0\xB9 \xF0\x9F\x98\x80";   // Latin + CJK + Cyrillic + emoji
}  // namespace

// Core regression guard: a non-ASCII value must survive set -> save -> reload
// -> get unchanged. If ConvertToStore silently produced empty output (the
// failure mode the simpleini review flagged) the value would come back empty
// and this would fail.
TEST(settings_ini, utf8_value_roundtrips_through_save_and_reload) {
  temp_dir dir;
  auto file = dir.file("utf8.ini");
  write_file(file, "");
  mock_settings_core core;
  {
    settings::INISettings s(&core, "test", ini_context(file));
    s.set_real_value({"/section", "latin"}, settings::settings_interface_impl::conainer(kUtf8Latin, /*dirty=*/true));
    s.set_real_value({"/section", "cjk"}, settings::settings_interface_impl::conainer(kUtf8Cjk, /*dirty=*/true));
    s.set_real_value({"/section", "mixed"}, settings::settings_interface_impl::conainer(kUtf8Mixed, /*dirty=*/true));
    s.save(false);
  }
  settings::INISettings reloaded(&core, "test", ini_context(file));
  auto latin = reloaded.get_real_string({"/section", "latin"});
  auto cjk = reloaded.get_real_string({"/section", "cjk"});
  auto mixed = reloaded.get_real_string({"/section", "mixed"});
  ASSERT_TRUE(latin.has_value());
  ASSERT_TRUE(cjk.has_value());
  ASSERT_TRUE(mixed.has_value());
  EXPECT_EQ(*latin, kUtf8Latin);
  EXPECT_EQ(*cjk, kUtf8Cjk);
  EXPECT_EQ(*mixed, kUtf8Mixed);
}

// The on-disk encoding must be the actual UTF-8 byte sequence produced by
// ConvertToStore, not the platform's narrow code page. Finding the raw bytes
// proves the store is UTF-8 and the multi-byte value was not truncated.
TEST(settings_ini, utf8_value_is_written_as_utf8_bytes_on_disk) {
  temp_dir dir;
  auto file = dir.file("utf8_bytes.ini");
  write_file(file, "");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_real_value({"/section", "key"}, settings::settings_interface_impl::conainer(kUtf8Latin, /*dirty=*/true));
  s.save(false);

  const std::string content = settings_test::read_file(file);
  // The accented char must be the two UTF-8 bytes C3 A9...
  EXPECT_NE(content.find(kUtf8Latin), std::string::npos);
  // ...and must not have been written as a single Latin-1 0xE9 byte.
  EXPECT_EQ(content.find("caf\xE9"), std::string::npos);
}

// Non-ASCII characters in a key name cross the same converter as values and
// must round-trip too.
TEST(settings_ini, utf8_key_name_roundtrips) {
  temp_dir dir;
  auto file = dir.file("utf8_key.ini");
  write_file(file, "");
  mock_settings_core core;
  {
    settings::INISettings s(&core, "test", ini_context(file));
    s.set_real_value({"/section", kUtf8Cjk}, settings::settings_interface_impl::conainer(std::string("value"), /*dirty=*/true));
    s.save(false);
  }
  settings::INISettings reloaded(&core, "test", ini_context(file));
  auto v = reloaded.get_real_string({"/section", kUtf8Cjk});
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "value");
}

// save_sorted() snapshots every value and re-inserts it into a fresh
// CSimpleIni before saving, running values through the converter a second
// time. A non-ASCII value must survive that path as well.
TEST(settings_ini, utf8_value_survives_save_sorted) {
  temp_dir dir;
  auto file = dir.file("utf8_sorted.ini");
  write_file(file, "");
  mock_settings_core core;
  {
    settings::INISettings s(&core, "test", ini_context(file));
    s.set_real_value({"/section", "key"}, settings::settings_interface_impl::conainer(kUtf8Mixed, /*dirty=*/true));
    s.save_sorted();
  }
  settings::INISettings reloaded(&core, "test", ini_context(file));
  auto v = reloaded.get_real_string({"/section", "key"});
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, kUtf8Mixed);
}

// An empty value must still round-trip as empty. This pins down the new
// ConvertFromStore/ConvertToStore guard, which returns false only when a
// NON-empty input converts to empty: an empty input must not be mistaken for
// a conversion failure.
TEST(settings_ini, empty_value_roundtrips) {
  temp_dir dir;
  auto file = dir.file("empty_val.ini");
  write_file(file, "");
  mock_settings_core core;
  {
    settings::INISettings s(&core, "test", ini_context(file));
    s.set_real_value({"/section", "key"}, settings::settings_interface_impl::conainer(std::string(""), /*dirty=*/true));
    s.save(false);
  }
  settings::INISettings reloaded(&core, "test", ini_context(file));
  auto v = reloaded.get_real_string({"/section", "key"});
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "");
}

// --- get_local_sections ------------------------------------------------------
// "What has *this* store been configured with?", as opposed to get_sections,
// which folds in every included file.
//
// The distinction is the whole basis of the local-override reporting: a
// fleet-managed host includes a fleet.ini full of sections it did not choose,
// so an implementation that counted those would tell the operator (and the
// fleet server) that every enrolled host is locally configured. The negative
// case below is therefore the one that matters.

TEST(settings_ini, get_local_sections_lists_this_stores_own_sections) {
  temp_dir dir;
  auto file = dir.file("local.ini");
  write_file(file, "[/alpha]\nx=1\n[/beta]\ny=2\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));

  const auto sections = s.get_local_sections("");
  EXPECT_NE(std::find(sections.begin(), sections.end(), "/alpha"), sections.end());
  EXPECT_NE(std::find(sections.begin(), sections.end(), "/beta"), sections.end());
}

TEST(settings_ini, get_local_sections_excludes_sections_that_came_from_an_include) {
  temp_dir dir;
  auto included = dir.file("included.ini");
  write_file(included, "[/from-the-include]\nz=3\n");
  auto file = dir.file("local.ini");
  write_file(file, "[/mine]\nx=1\n");

  // The default mock returns null from create_instance, which is what
  // add_child_unsafe is documented to expect a test to override.
  ini_child_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.add_child_unsafe("child", ini_context(included));

  // get_sections merges the include in - that is what a reader wants...
  const auto merged = s.get_sections("");
  EXPECT_NE(std::find(merged.begin(), merged.end(), "/from-the-include"), merged.end())
      << "sanity: the child really is attached, or the negative below proves nothing";

  // ...and get_local_sections must not.
  const auto local = s.get_local_sections("");
  EXPECT_NE(std::find(local.begin(), local.end(), "/mine"), local.end());
  EXPECT_EQ(std::find(local.begin(), local.end(), "/from-the-include"), local.end())
      << "an included section is not local configuration";
}

// #565: [/includes] is consulted in the order the file lists it - the first
// include that sets a key wins - not in the alphabetical order of the aliases,
// which is how SimpleIni hands back a section's keys.
TEST(settings_ini, includes_are_consulted_in_file_order_not_alias_order) {
  temp_dir dir;
  auto a = dir.file("a.ini");
  write_file(a, "[/shared]\nkey=from-a\n");
  auto b = dir.file("b.ini");
  write_file(b, "[/shared]\nkey=from-b\n");
  auto file = dir.file("main.ini");
  // Alias "d" sorts after alias "a", but is written first.
  write_file(file, "[/includes]\nd=" + ini_context(a) + "\na=" + ini_context(b) + "\n");

  ini_child_core core;
  settings::INISettings s(&core, "test", ini_context(file));

  const auto value = s.get_string("/shared", "key");
  ASSERT_TRUE(value.is_initialized()) << "sanity: the includes were loaded";
  EXPECT_EQ(value.value(), "from-a");
}

TEST(settings_ini, get_local_sections_on_an_empty_store_lists_nothing_of_its_own) {
  // A fresh install: the file exists but carries no configuration. Only the
  // auto-registered /includes may show up, which is what the caller filters on.
  temp_dir dir;
  auto file = dir.file("empty.ini");
  write_file(file, "; nothing here\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));

  for (const std::string &section : s.get_local_sections("")) {
    EXPECT_EQ(section, "/includes") << "unexpected section in an empty store: " << section;
  }
}

TEST(settings_ini, get_local_sections_includes_values_set_but_not_yet_saved) {
  // Configuration written this session counts as local straight away - it would
  // be odd for `nscp settings --set` to be invisible until the next save.
  temp_dir dir;
  auto file = dir.file("pending.ini");
  write_file(file, "; nothing here\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/pending", "key", "value");

  const auto sections = s.get_local_sections("");
  EXPECT_NE(std::find(sections.begin(), sections.end(), "/pending"), sections.end());
}

// The pending-change bookkeeping lives in settings_interface_impl, but it is
// only correct if the backend really did take the write. These two run the
// same scenarios as settings_interface_impl_test through the ini backend and
// an actual file on disk.
TEST(settings_ini, get_changes_is_empty_after_a_save) {
  temp_dir dir;
  auto file = dir.file("changes.ini");
  write_file(file, "; nothing here\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/section", "key", "value");
  ASSERT_FALSE(s.get_changes().empty()) << "the edit is pending before the save";

  s.save(false);

  EXPECT_TRUE(s.get_changes().empty()) << "and settled once written";
  EXPECT_NE(settings_test::read_file(file).find("value"), std::string::npos);
  // The cleanup must not cost us the section or the value.
  auto v = s.get_string("/section", "key");
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "value");
  const auto sections = s.get_local_sections("");
  EXPECT_NE(std::find(sections.begin(), sections.end(), "/section"), sections.end());
}

TEST(settings_ini, get_changes_is_empty_after_a_deletion_is_saved) {
  temp_dir dir;
  auto file = dir.file("changes_del.ini");
  write_file(file, "[/section]\nkey = doomed\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.remove_key("/section", "key");
  ASSERT_FALSE(s.get_changes().empty());

  s.save(false);

  EXPECT_TRUE(s.get_changes().empty());
  EXPECT_EQ(settings_test::read_file(file).find("doomed"), std::string::npos);
  EXPECT_FALSE(s.get_string("/section", "key").has_value()) << "and it stays gone for readers";
}

// --- [/includes] value resolution (issue #636) -------------------------------
// A key defined in an included file must resolve through the parent store both
// ways: enumeration (get_keys) AND the value read (get_string). Issue #636 was
// the halfway failure: the Scheduler saw the schedule keys from an included
// file but every value came back empty, so each schedule lost its command.
// These pin the full scenario from that report so it cannot quietly come back.

TEST(settings_ini, include_file_keys_and_values_resolve_through_the_parent) {
  temp_dir dir;
  auto included = dir.file("checks.ini");
  write_file(included,
             "[/settings/scheduler/schedules]\n"
             "test_swap=alias_swap2\n");
  auto file = dir.file("nsclient.ini");
  write_file(file, "[/includes]\nchecks=" + ini_context(included) + "\n");

  ini_child_core core;
  settings::INISettings s(&core, "master", ini_context(file));

  const auto keys = s.get_keys("/settings/scheduler/schedules");
  ASSERT_NE(std::find(keys.begin(), keys.end(), "test_swap"), keys.end()) << "the included key must be enumerated";
  EXPECT_TRUE(s.has_key("/settings/scheduler/schedules", "test_swap"));
  // The value read is what #636 lost: enumerated but empty.
  EXPECT_EQ(s.get_string("/settings/scheduler/schedules", "test_swap", ""), "alias_swap2");
}

TEST(settings_ini, include_directory_keys_and_values_resolve_through_the_parent) {
  // The exact #636 setup: [/includes] points at a *directory*, and the
  // schedules live in a file inside it. That chains two stores (main ->
  // directory -> file), so the value has to survive two child hops.
  temp_dir dir;
  boost::filesystem::path sub = dir.path() / "ini";
  boost::filesystem::create_directories(sub);
  write_file(sub / "checks.ini",
             "[/settings/scheduler/schedules]\n"
             "test_swap=alias_swap2\n"
             "test_swap2=check_swap\n");
  auto file = dir.file("nsclient.ini");
  write_file(file,
             "[/includes]\n"
             "otherfiles=" + sub.generic_string() + "/\n"
             "[/settings/scheduler/schedules]\n"
             "uptime=check_uptime\n");

  ini_child_core core;
  settings::INISettings s(&core, "master", ini_context(file));

  const auto keys = s.get_keys("/settings/scheduler/schedules");
  EXPECT_NE(std::find(keys.begin(), keys.end(), "uptime"), keys.end());
  ASSERT_NE(std::find(keys.begin(), keys.end(), "test_swap"), keys.end());
  ASSERT_NE(std::find(keys.begin(), keys.end(), "test_swap2"), keys.end());

  EXPECT_EQ(s.get_string("/settings/scheduler/schedules", "uptime", ""), "check_uptime");
  EXPECT_EQ(s.get_string("/settings/scheduler/schedules", "test_swap", ""), "alias_swap2");
  EXPECT_EQ(s.get_string("/settings/scheduler/schedules", "test_swap2", ""), "check_swap");
}

TEST(settings_ini, save_survives_a_directory_include) {
  // Found while pinning #636: the directory store has no file of its own, but
  // save() handed the directory path to SaveFile anyway. The resulting EISDIR
  // propagated out of the child save, so on an agent with a directory include
  // every settings write (`nscp settings --set`, the web UI) failed and the
  // main file was never written.
  temp_dir dir;
  boost::filesystem::path sub = dir.path() / "ini";
  boost::filesystem::create_directories(sub);
  write_file(sub / "checks.ini", "[/settings/scheduler/schedules]\ntest_swap=alias_swap2\n");
  auto file = dir.file("nsclient.ini");
  write_file(file, "[/includes]\notherfiles=" + sub.generic_string() + "/\n");

  ini_child_core core;
  settings::INISettings s(&core, "master", ini_context(file));
  s.set_string("/settings/log", "level", "debug");
  ASSERT_NO_THROW(s.save(false));

  // The write must actually have landed in the main file.
  EXPECT_NE(settings_test::read_file(file).find("level"), std::string::npos);
  // ... and the included file must still be intact.
  EXPECT_EQ(s.get_string("/settings/scheduler/schedules", "test_swap", ""), "alias_swap2");
}

TEST(settings_ini, include_directory_sections_and_subkeys_resolve_through_the_parent) {
  // A schedule written as its own section inside the included file: the object
  // reader walks get_sections + get_keys + get_string on the sub-path, so all
  // three have to fold the include in.
  temp_dir dir;
  boost::filesystem::path sub = dir.path() / "ini";
  boost::filesystem::create_directories(sub);
  write_file(sub / "sections.ini",
             "[/settings/scheduler/schedules/fancy]\n"
             "command=check_ok\n"
             "interval=30s\n");
  auto file = dir.file("nsclient.ini");
  write_file(file, "[/includes]\notherfiles=" + sub.generic_string() + "/\n");

  ini_child_core core;
  settings::INISettings s(&core, "master", ini_context(file));

  const auto sections = s.get_sections("/settings/scheduler/schedules");
  ASSERT_NE(std::find(sections.begin(), sections.end(), "fancy"), sections.end());
  EXPECT_EQ(s.get_keys("/settings/scheduler/schedules/fancy").size(), 2u);
  EXPECT_EQ(s.get_string("/settings/scheduler/schedules/fancy", "command", ""), "check_ok");
  EXPECT_EQ(s.get_string("/settings/scheduler/schedules/fancy", "interval", ""), "30s");
}

#ifndef WIN32
// A file made only of invalid UTF-8 converts to nothing, which SimpleIni
// reports as a general failure from LoadFile. That fails the load for any
// uid, so these run in the CI containers too, where the tests run as root
// and an unreadable file would not be. Windows is left out: there
// MultiByteToWideChar substitutes U+FFFD for the bad bytes and the load
// succeeds.
namespace {
const std::string kNotUtf8 = "\xff\xfe\xff";
}  // namespace

TEST(settings_ini, load_error_on_construction_names_the_file) {
  temp_dir dir;
  auto file = dir.file("broken.ini");
  write_file(file, kNotUtf8);
  mock_settings_core core;
  try {
    settings::INISettings s(&core, "test", ini_context(file));
    FAIL() << "constructing a store on a file that does not load did not throw";
  } catch (const settings::settings_exception &e) {
    const std::string reason = e.what();
    EXPECT_NE(reason.find("Failed to load file"), std::string::npos) << reason;
    EXPECT_NE(reason.find(file.filename().string()), std::string::npos) << reason;
  }
}

TEST(settings_ini, load_error_on_reload_names_the_file) {
  // clear_cache() holds the settings mutex while real_clear_cache() reloads
  // the file, and that mutex is not recursive. Anything on the error path
  // that took it again would surface here as a lock timeout in place of the
  // load failure, five seconds later.
  temp_dir dir;
  auto file = dir.file("reloaded.ini");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  write_file(file, kNotUtf8);
  try {
    s.clear_cache();
    FAIL() << "reloading a file that does not load did not throw";
  } catch (const settings::settings_exception &e) {
    const std::string reason = e.what();
    EXPECT_NE(reason.find("Failed to load file"), std::string::npos) << reason;
    EXPECT_NE(reason.find(file.filename().string()), std::string::npos) << reason;
  }
}
#endif

// The in-memory view after a runtime removal has to match what the file then
// holds: a key that comes back from get_keys() but not from the file is a key
// the agent invents, with no value, on its next reload.
TEST(settings_ini, a_removed_key_stays_gone_from_the_store_and_the_file) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/scripts", "gone.py", "gone.py");
  s.set_string("/scripts", "kept.py", "kept.py");
  s.save(false);

  s.remove_key("/scripts", "gone.py");
  s.save(false);

  EXPECT_EQ((settings::settings_interface::string_list{"kept.py"}), s.get_keys("/scripts"));
  settings::INISettings reread(&core, "reread", ini_context(file));
  EXPECT_EQ((settings::settings_interface::string_list{"kept.py"}), reread.get_keys("/scripts"));
}

TEST(settings_ini, removing_a_path_leaves_its_sub_sections_as_stored) {
  // A section is a flat name in the file: removing [/dead] does not remove
  // [/dead/sub], so its keys - and their values - are still there, both in the
  // store and in the file. Forgetting them in memory would only make the two
  // disagree.
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/dead", "key", "value");
  s.set_string("/dead/sub", "nested", "still here");
  s.save(false);

  s.remove_path("/dead");
  s.save(false);

  EXPECT_TRUE(s.get_keys("/dead").empty());
  EXPECT_EQ((settings::settings_interface::string_list{"nested"}), s.get_keys("/dead/sub"));
  EXPECT_EQ("still here", s.get_string("/dead/sub", "nested").value());

  settings::INISettings reread(&core, "reread", ini_context(file));
  EXPECT_TRUE(reread.get_keys("/dead").empty());
  EXPECT_EQ((settings::settings_interface::string_list{"nested"}), reread.get_keys("/dead/sub"));
}

// ---------------------------------------------------------------------------
// A store the agent may read but not write (a packaged Unix install).
// ---------------------------------------------------------------------------

TEST(settings_ini, a_writable_file_reports_that_it_can_be_saved) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));

  const settings::settings_interface::save_status status = s.get_save_status();
  EXPECT_TRUE(status.writable);
  // Compared as paths: the store keeps the name its context gave it, which
  // on Windows is written with forward slashes.
  EXPECT_EQ(file.generic_string(), boost::filesystem::path(s.get_store_file()).generic_string());
  // Asking is not a write: a client polls this.
  EXPECT_EQ("[/foo]\nbar=baz\n", settings_test::read_file(file));
}

TEST(settings_ini, a_file_that_is_not_there_yet_can_be_saved_when_its_folder_can_be_written) {
  temp_dir dir;
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(dir.file("new.ini")));
  EXPECT_TRUE(s.get_save_status().writable);
}

#ifndef WIN32
TEST(settings_ini, a_read_only_file_reports_that_it_cannot_be_saved) {
  // Root writes through any mode, so there is nothing to observe as root.
  if (::geteuid() == 0) GTEST_SKIP() << "needs an unprivileged account";
  temp_dir dir;
  auto file = dir.file("a.ini");
  write_file(file, "[/foo]\nbar=baz\n");
  ASSERT_EQ(0, ::chmod(file.string().c_str(), 0440));
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));

  const settings::settings_interface::save_status status = s.get_save_status();
  EXPECT_FALSE(status.writable);
  EXPECT_EQ(file.string(), status.file);
  EXPECT_NE(std::string::npos, status.reason.find("errno=13")) << status.reason;
}
#endif

TEST(settings_ini, staging_writes_the_file_a_save_would_have_and_changes_nothing_else) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  const std::string original = "[/foo]\nbar=baz\ngone=soon\n";
  write_file(file, original);
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/foo", "bar", "changed");
  s.set_string("/new", "key", "value");
  s.remove_key("/foo", "gone");

  ASSERT_TRUE(s.save_pending_to(staged.string()));

  // The staged file is the configuration with the changes in it...
  settings::INISettings would_be(&core, "staged", ini_context(staged));
  EXPECT_EQ("changed", would_be.get_string("/foo", "bar").value());
  EXPECT_EQ("value", would_be.get_string("/new", "key").value());
  EXPECT_FALSE(would_be.get_string("/foo", "gone").is_initialized());
  // ...the store on disk is as it was...
  EXPECT_EQ(original, settings_test::read_file(file));
  // ...and the store still knows the changes are not saved: the old value is
  // what it reads from disk, and the edits are still pending.
  EXPECT_EQ("baz", s.get_real_string({"/foo", "bar"}).value());
  std::size_t pending_keys = 0;
  for (const settings::settings_interface::change_entry &change : s.get_changes()) {
    if (!change.key.empty()) ++pending_keys;
  }
  EXPECT_EQ(3u, pending_keys);
  EXPECT_EQ("changed", s.get_string("/foo", "bar").value());

  // A save that does work afterwards writes them.
  s.save(false);
  EXPECT_NE(std::string::npos, settings_test::read_file(file).find("changed"));
  EXPECT_TRUE(s.get_changes().empty());
}

#ifndef WIN32
TEST(settings_ini, the_staged_file_is_private_and_never_written_through_a_link) {
  // It holds the credentials nsclient.ini does, and its name is one the
  // service account - or whoever runs code as it - could have pointed
  // elsewhere beforehand.
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  auto victim = dir.file("victim");
  write_file(file, "[/foo]\nbar=baz\n");
  write_file(victim, "untouched");
  ASSERT_EQ(0, ::symlink(victim.string().c_str(), staged.string().c_str()));
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/foo", "bar", "secret");

  ASSERT_TRUE(s.save_pending_to(staged.string()));

  EXPECT_EQ("untouched", settings_test::read_file(victim));
  struct stat info {};
  ASSERT_EQ(0, ::lstat(staged.string().c_str(), &info));
  EXPECT_TRUE(S_ISREG(info.st_mode));
  EXPECT_EQ(static_cast<mode_t>(0600), info.st_mode & 0777);
}
#endif

// The staged file replaces the whole configuration, so it has to be built on
// the file as it is now: built on what the agent read at start, installing
// it would take back an edit made by hand in between.
TEST(settings_ini, staging_keeps_an_edit_made_to_the_file_after_it_was_loaded) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\nhand=old\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/foo", "bar", "changed");
  write_file(file, "[/foo]\nbar=baz\nhand=edited\n[/added]\nby=hand\n");

  ASSERT_TRUE(s.save_pending_to(staged.string()));

  settings::INISettings would_be(&core, "staged", ini_context(staged));
  EXPECT_EQ("changed", would_be.get_string("/foo", "bar").value());
  EXPECT_EQ("edited", would_be.get_string("/foo", "hand").value());
  EXPECT_EQ("hand", would_be.get_string("/added", "by").value());
  // The running agent still reads what it read at start.
  EXPECT_EQ("old", s.get_real_string({"/foo", "hand"}).value());
}

// Staged, agent restarted, staged again: the first change is in no process's
// memory any more, only in the staged file.
TEST(settings_ini, staging_builds_on_what_an_earlier_process_staged) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  {
    settings::INISettings first(&core, "first", ini_context(file));
    first.set_string("/foo", "first", "one");
    ASSERT_TRUE(first.save_pending_to(staged.string()));
  }
  settings::INISettings second(&core, "second", ini_context(file));
  second.set_string("/foo", "second", "two");
  ASSERT_TRUE(second.save_pending_to(staged.string()));

  settings::INISettings would_be(&core, "staged", ini_context(staged));
  EXPECT_EQ("one", would_be.get_string("/foo", "first").value());
  EXPECT_EQ("two", would_be.get_string("/foo", "second").value());
}

// A change staged and then taken back in the same process is not staged the
// second time: its own pending changes are the whole story.
TEST(settings_ini, staging_again_in_the_same_process_drops_a_change_that_was_taken_back) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/foo", "bar", "changed");
  ASSERT_TRUE(s.save_pending_to(staged.string()));
  s.set_string("/foo", "bar", "baz");
  ASSERT_TRUE(s.save_pending_to(staged.string()));

  settings::INISettings would_be(&core, "staged", ini_context(staged));
  EXPECT_EQ("baz", would_be.get_string("/foo", "bar").value());
}

// A staged file the configuration has overtaken is stale - installing it is
// refused - so it is replaced, not built on.
TEST(settings_ini, staging_replaces_a_staged_file_older_than_the_configuration) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(staged, "[/foo]\nstale=yes\n");
  write_file(file, "[/foo]\nbar=baz\n");
  boost::filesystem::last_write_time(staged, std::time(nullptr) - 3600);
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  s.set_string("/foo", "bar", "changed");
  ASSERT_TRUE(s.save_pending_to(staged.string()));

  settings::INISettings would_be(&core, "staged", ini_context(staged));
  EXPECT_EQ("changed", would_be.get_string("/foo", "bar").value());
  EXPECT_FALSE(would_be.get_string("/foo", "stale").is_initialized());
  EXPECT_FALSE(boost::filesystem::exists(dir.file("a.ini.pending.partial")));
}

// A change to a key an include defines is kept in the include, so it is in
// no staged file: the include is saved where it is.
TEST(settings_ini, the_includes_with_changes_are_saved_on_their_own) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto include = dir.file("child.ini");
  write_file(include, "[/child]\nkey=old\n");
  write_file(file, "[/includes]\nchild=" + ini_context(include) + "\n[/foo]\nbar=baz\n");
  ini_child_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  ASSERT_EQ("old", s.get_string("/child", "key").value());
  s.set_string("/child", "key", "new");
  s.set_string("/foo", "bar", "changed");

  EXPECT_TRUE(s.save_changed_includes().empty());

  EXPECT_NE(std::string::npos, settings_test::read_file(include).find("new"));
  // This store's own change is not part of it.
  EXPECT_EQ(std::string::npos, settings_test::read_file(file).find("changed"));
}

// What tells a staged file that is still current from a stale one is what
// the file says it was built on, not the clock: a replacement that keeps an
// older modification time is a change all the same.
TEST(settings_ini, staging_does_not_build_on_a_staged_file_built_on_another_configuration) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  {
    settings::INISettings first(&core, "first", ini_context(file));
    first.set_string("/foo", "first", "one");
    ASSERT_TRUE(first.save_pending_to(staged.string()));
  }
  // Replaced, with a time that says it is older than the staged file.
  write_file(file, "[/foo]\nbar=replaced\n");
  boost::filesystem::last_write_time(file, std::time(nullptr) - 3600);

  settings::INISettings second(&core, "second", ini_context(file));
  second.set_string("/foo", "second", "two");
  ASSERT_TRUE(second.save_pending_to(staged.string()));

  settings::INISettings would_be(&core, "staged", ini_context(staged));
  EXPECT_EQ("replaced", would_be.get_string("/foo", "bar").value());
  EXPECT_EQ("two", would_be.get_string("/foo", "second").value());
  EXPECT_FALSE(would_be.get_string("/foo", "first").is_initialized());
}

// What an agent staged before it was restarted is in nobody's memory any
// more: the staged file is the only place it exists, however often the new
// agent stages on top of it.
TEST(settings_ini, staging_twice_after_a_restart_keeps_what_the_earlier_process_staged) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  {
    settings::INISettings first(&core, "first", ini_context(file));
    first.set_string("/foo", "first", "one");
    ASSERT_TRUE(first.save_pending_to(staged.string()));
  }
  settings::INISettings second(&core, "second", ini_context(file));
  second.set_string("/foo", "second", "two");
  ASSERT_TRUE(second.save_pending_to(staged.string()));
  second.set_string("/foo", "third", "three");
  ASSERT_TRUE(second.save_pending_to(staged.string()));

  settings::INISettings would_be(&core, "staged", ini_context(staged));
  EXPECT_EQ("one", would_be.get_string("/foo", "first").value());
  EXPECT_EQ("two", would_be.get_string("/foo", "second").value());
  EXPECT_EQ("three", would_be.get_string("/foo", "third").value());
}

// Throwing this process's changes away does not throw away another's: the
// staged file goes back to what the earlier process left.
TEST(settings_ini, load_puts_back_what_an_earlier_process_staged) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  {
    settings::INISettings first(&core, "first", ini_context(file));
    first.set_string("/foo", "first", "one");
    ASSERT_TRUE(first.save_pending_to(staged.string()));
  }
  const std::string as_left = settings_test::read_file(staged);

  settings::INISettings second(&core, "second", ini_context(file));
  second.set_string("/foo", "second", "two");
  ASSERT_TRUE(second.save_pending_to(staged.string()));
  ASSERT_NE(as_left, settings_test::read_file(staged));
  second.load();

  EXPECT_EQ(as_left, settings_test::read_file(staged));
}

// Nor does saving them: the file gets this process's changes, and the staged
// file stays, as the earlier process's changes on top of the file just saved.
TEST(settings_ini, save_keeps_what_an_earlier_process_staged_as_still_to_install) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  {
    settings::INISettings first(&core, "first", ini_context(file));
    first.set_string("/foo", "first", "one");
    ASSERT_TRUE(first.save_pending_to(staged.string()));
  }
  settings::INISettings second(&core, "second", ini_context(file));
  second.set_string("/foo", "second", "two");
  ASSERT_TRUE(second.save_pending_to(staged.string()));
  second.save(false);

  EXPECT_NE(settings_test::read_file(file).find("second"), std::string::npos);
  EXPECT_EQ(settings_test::read_file(file).find("first"), std::string::npos);
  ASSERT_TRUE(boost::filesystem::exists(staged));
  // Still installable, and what it would change is the earlier change alone.
  const settings::pending::apply_result result = settings::pending::apply(staged.string(), file.string(), false, true);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_EQ(1u, result.changes.size());
  EXPECT_EQ("first", result.changes.front().key);
}

#ifndef WIN32
// A file the agent could read when it started and cannot any more: the
// staged configuration is still the whole one, from what the agent read.
TEST(settings_ini, staging_a_file_that_can_no_longer_be_read_stages_the_whole_configuration) {
  if (::geteuid() == 0) GTEST_SKIP() << "needs an unprivileged account";
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  ASSERT_EQ("baz", s.get_string("/foo", "bar").value());
  ASSERT_EQ(0, ::chmod(file.string().c_str(), 0));

  s.set_string("/foo", "added", "value");
  ASSERT_TRUE(s.save_pending_to(staged.string()));
  ::chmod(file.string().c_str(), 0600);

  settings::INISettings would_be(&core, "staged", ini_context(staged));
  EXPECT_EQ("baz", would_be.get_string("/foo", "bar").value());
  EXPECT_EQ("value", would_be.get_string("/foo", "added").value());
}
#endif

// Throwing the unsaved changes away throws away what was staged from them,
// and so does saving them after all. A file another process staged is left.
TEST(settings_ini, load_and_save_remove_what_this_process_staged_and_nothing_else) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto staged = dir.file("a.ini.pending");
  write_file(file, "[/foo]\nbar=baz\n");
  mock_settings_core core;
  settings::INISettings s(&core, "test", ini_context(file));

  s.set_string("/foo", "bar", "changed");
  ASSERT_TRUE(s.save_pending_to(staged.string()));
  s.load();
  EXPECT_FALSE(boost::filesystem::exists(staged));

  s.set_string("/foo", "bar", "changed");
  ASSERT_TRUE(s.save_pending_to(staged.string()));
  s.save(false);
  EXPECT_FALSE(boost::filesystem::exists(staged));

  write_file(staged, "[/foo]\nfrom=elsewhere\n");
  s.set_string("/foo", "bar", "again");
  s.save(false);
  EXPECT_TRUE(boost::filesystem::exists(staged)) << "not this process's to remove";
}

TEST(settings_ini, only_this_stores_own_changes_count_as_its_own) {
  temp_dir dir;
  auto file = dir.file("a.ini");
  auto include = dir.file("child.ini");
  write_file(include, "[/child]\nkey=old\n");
  write_file(file, "[/includes]\nchild=" + ini_context(include) + "\n[/foo]\nbar=baz\n");
  ini_child_core core;
  settings::INISettings s(&core, "test", ini_context(file));
  EXPECT_FALSE(s.has_own_changes());
  s.set_string("/child", "key", "new");
  EXPECT_FALSE(s.has_own_changes()) << "that one is the include's";
  s.set_string("/foo", "bar", "changed");
  EXPECT_TRUE(s.has_own_changes());
}
