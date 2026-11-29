// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <boost/program_options.hpp>
#include <boost/tuple/tuple.hpp>
#include <bytes/char_buffer.hpp>
#include <check/check_mk_format.hpp>
#include <check/duration_keyword.hpp>
#include <ctime>
#include <error/error.hpp>
#include <memory>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <parsers/where/format_functions.hpp>
#include <parsers/where/helpers.hpp>
#include <str/format.hpp>
#include <str/saturate.hpp>
#include <str/xtos.hpp>
#include <utility>

#include "check_drive.hpp"
#include "drive_trend.hpp"
#include "storage_facts.hpp"

#ifdef WIN32
#include <Windows.h>
#endif

namespace npo = nscapi::program_options;
namespace po = boost::program_options;

constexpr int drive_type_total = 0x77;

std::string type_to_string(const long long type) {
  if (type == DRIVE_FIXED) return "fixed";
  if (type == DRIVE_CDROM) return "cdrom";
  if (type == DRIVE_REMOVABLE) return "removable";
  if (type == DRIVE_REMOTE) return "remote";
  if (type == DRIVE_RAMDISK) return "ramdisk";
  if (type == DRIVE_UNKNOWN) return "unknown";
  if (type == DRIVE_NO_ROOT_DIR) return "no_root_dir";
  if (type == drive_type_total) return "total";
  return "unknown";
}

struct drive_container {
  std::string id;
  std::string letter;
  std::string letter_only;
  std::string name;
  // Filesystem name as reported by the OS (`GetVolumeInformation`):
  // typically "NTFS", "FAT32", "exFAT", "ReFS", "CDFS", … Empty if the
  // information could not be retrieved (unmounted/unavailable volumes).
  // Exposed to filter expressions via the `filesystem` keyword (alias `fs`).
  std::string fs;
  bool is_mounted;
  enum drive_flags {
    df_none = 0,
    df_removable = 0x1,
    df_hotplug = 0x2,
    df_mounted = 0x4,
    df_readable = 0x8,
    df_writable = 0x16,
    df_erasable = 0x32

  };

  unsigned long long type;
  drive_flags flags;

 private:
  drive_container() : is_mounted(false), type(0), flags(df_none) {}

 public:
  drive_container(std::string id, const std::string &letter, std::string name, std::string fs, bool is_mounted, unsigned long long type, drive_flags flags)
      : id(std::move(id)), letter(letter), name(std::move(name)), fs(std::move(fs)), is_mounted(is_mounted), type(type), flags(flags) {
    letter_only = letter.substr(0, 1);
  }
  drive_container(const drive_container &other) = default;
  drive_container &operator=(const drive_container &other) = default;
};

inline drive_container::drive_flags operator|=(drive_container::drive_flags &a, const drive_container::drive_flags b) {
  return a = static_cast<drive_container::drive_flags>(static_cast<int>(a) | static_cast<int>(b));
}

struct filter_obj {
  drive_container drive;
  UINT drive_type;
  long long user_free;
  long long total_free;
  long long drive_size;
  bool has_size;
  bool has_type;
  bool unreadable;
  // Used-space trend over the chosen window (invalid/0-sample when the drive
  // has no collector history); the total row aggregates instead.
  trend::slope_result trend_;
  bool is_total_;
  drive_trend::total_values trend_total_;
  // The collector's hour and day change in used space for this drive (unset
  // without enough history), copied in so the record owns it; the total row
  // adds them up instead.
  used_history::changes changes_;
  used_history::change_total changes_total_;

  explicit filter_obj(const drive_container &drive)
      : drive(drive), drive_type(0), user_free(0), total_free(0), drive_size(0), has_size(false), has_type(false), unreadable(true), is_total_(false) {};

  std::string get_drive() const { return drive.letter; }
  std::string get_letter() const {
    if (drive.letter.size() >= 2) {
      if (drive.letter[1] == ':') {
        return drive.letter.substr(0, 1);
      }
    }
    return "";
  }
  std::string show() const {
    if (!drive.letter.empty()) {
      return drive.letter;
    }
    return drive.id;
  }
  std::string get_name() const { return drive.name; }
  std::string get_id() const { return drive.id; }
  std::string get_drive_or_id() const { return drive.letter.empty() ? drive.id : drive.letter; }
  std::string get_drive_or_name() const { return drive.letter.empty() ? drive.name : drive.letter; }
  // Filesystem name as reported by the OS (e.g. "NTFS", "FAT32", "exFAT",
  // "ReFS"). Empty string when the volume is not readable.
  std::string get_filesystem() const { return drive.fs; }
  std::string get_flags() const {
    std::string ret;
    if ((drive.flags & drive_container::df_mounted) == drive_container::df_mounted) str::format::append_list(ret, "mounted");
    if ((drive.flags & drive_container::df_hotplug) == drive_container::df_hotplug) str::format::append_list(ret, "hotplug");
    if ((drive.flags & drive_container::df_removable) == drive_container::df_removable) str::format::append_list(ret, "removable");
    if ((drive.flags & drive_container::df_readable) == drive_container::df_readable) str::format::append_list(ret, "readable");
    if ((drive.flags & drive_container::df_writable) == drive_container::df_writable) str::format::append_list(ret, "writable");
    if ((drive.flags & drive_container::df_erasable) == drive_container::df_erasable) str::format::append_list(ret, "erasable");
    return ret;
  }

  long long get_user_free(parsers::where::evaluation_context context) {
    get_size(context);
    return user_free;
  }
  long long get_total_free(parsers::where::evaluation_context context) {
    get_size(context);
    return total_free;
  }
  long long get_drive_size(parsers::where::evaluation_context context) {
    get_size(context);
    return drive_size;
  }
  long long get_total_used(parsers::where::evaluation_context context) {
    get_size(context);
    return drive_size - total_free;
  }
  long long get_user_used(parsers::where::evaluation_context context) {
    get_size(context);
    return drive_size - user_free;
  }

  long long get_user_free_pct(parsers::where::evaluation_context context) {
    get_size(context);
    return str::format::calc_pct_round(user_free, drive_size);
  }
  long long get_total_free_pct(parsers::where::evaluation_context context) {
    get_size(context);
    return str::format::calc_pct_round(total_free, drive_size);
  }
  long long get_user_used_pct(parsers::where::evaluation_context context) { return 100 - get_user_free_pct(context); }
  long long get_total_used_pct(parsers::where::evaluation_context context) { return 100 - get_total_free_pct(context); }
  long long get_is_mounted(parsers::where::evaluation_context context) const { return drive.is_mounted ? 1 : 0; }

  std::string get_user_free_pct_human(parsers::where::evaluation_context context) {
    get_size(context);
    return str::format::format_pct(user_free, drive_size, context->get_number_format());
  }
  std::string get_total_free_pct_human(parsers::where::evaluation_context context) {
    get_size(context);
    return str::format::format_pct(total_free, drive_size, context->get_number_format());
  }
  std::string get_user_used_pct_human(parsers::where::evaluation_context context) {
    get_size(context);
    return str::format::format_pct(drive_size - user_free, drive_size, context->get_number_format());
  }
  std::string get_total_used_pct_human(parsers::where::evaluation_context context) {
    get_size(context);
    return str::format::format_pct(drive_size - total_free, drive_size, context->get_number_format());
  }

  std::string get_user_free_human(parsers::where::evaluation_context context) {
    return str::format::format_byte_units(get_user_free(context), context->get_number_format());
  }
  std::string get_total_free_human(parsers::where::evaluation_context context) {
    return str::format::format_byte_units(get_total_free(context), context->get_number_format());
  }
  std::string get_drive_size_human(parsers::where::evaluation_context context) {
    return str::format::format_byte_units(get_drive_size(context), context->get_number_format());
  }
  std::string get_total_used_human(parsers::where::evaluation_context context) {
    return str::format::format_byte_units(get_total_used(context), context->get_number_format());
  }
  std::string get_user_used_human(parsers::where::evaluation_context context) {
    return str::format::format_byte_units(get_user_used(context), context->get_number_format());
  }

  std::string get_type_as_string(parsers::where::evaluation_context context) { return type_to_string(get_type(context)); }

  long long get_removable(parsers::where::evaluation_context context) const {
    return (drive.flags & drive_container::df_removable) == drive_container::df_removable;
  }
  long long get_hotplug(parsers::where::evaluation_context context) const { return (drive.flags & drive_container::df_hotplug) == drive_container::df_hotplug; }
  long long get_mounted(parsers::where::evaluation_context context) const { return (drive.flags & drive_container::df_mounted) == drive_container::df_mounted; }
  long long get_readable(parsers::where::evaluation_context context) const {
    return (drive.flags & drive_container::df_readable) == drive_container::df_readable;
  }
  long long get_writable(parsers::where::evaluation_context context) const {
    return (drive.flags & drive_container::df_writable) == drive_container::df_writable;
  }
  long long get_erasable(parsers::where::evaluation_context context) const {
    return (drive.flags & drive_container::df_erasable) == drive_container::df_erasable;
  }
  long long get_media_type(parsers::where::evaluation_context context) const { return drive.type; }

  std::wstring get_volume_or_letter_w() {
    if (!drive.id.empty()) return utf8::cvt<std::wstring>(drive.id);
    return utf8::cvt<std::wstring>(drive.letter);
  }
  long long get_type(parsers::where::evaluation_context context) {
    if (has_type) return drive_type;
    drive_type = GetDriveType(get_volume_or_letter_w().c_str());
    has_type = true;
    return drive_type;
  }

  void get_size(parsers::where::evaluation_context context) {
    if (has_size) return;

    ULARGE_INTEGER freeBytesAvailableToCaller;
    ULARGE_INTEGER totalNumberOfBytes;
    ULARGE_INTEGER totalNumberOfFreeBytes;
    std::wstring drv = get_volume_or_letter_w();
    if (drv.size() == 1) drv = drv + L":\\";
    if (!GetDiskFreeSpaceEx(drv.c_str(), &freeBytesAvailableToCaller, &totalNumberOfBytes, &totalNumberOfFreeBytes)) {
      const DWORD err = GetLastError();
      // Always populate zero sizes so subsequent attribute lookups do not
      // re-enter this function. Specific error codes below additionally clear
      // the mounted/readable flags so the default filter excludes the drive.
      has_size = true;
      user_free = 0;
      total_free = 0;
      drive_size = 0;
      auto clear_flags = [&](int mask) { drive.flags = static_cast<drive_container::drive_flags>(static_cast<int>(drive.flags) & ~mask); };
      // A single transient, unattached or otherwise unavailable volume must not
      // abort the entire filter run (see issues #597, #404, #230, #679, #294).
      // Mark the drive as not mounted / not readable so the default filter
      // (mounted = 1 and readable = 1) excludes it, and avoid context->error
      // (which sets filter.has_errors() and aborts the whole response).
      switch (err) {
        case ERROR_FILE_NOT_FOUND:        // 2
        case ERROR_PATH_NOT_FOUND:        // 3
        case ERROR_NOT_READY:             // 21
        case ERROR_BAD_NETPATH:           // 53
        case ERROR_DEV_NOT_EXIST:         // 55
        case ERROR_ADAP_HDW_ERR:          // 57
        case ERROR_BAD_NET_NAME:          // 67
        case ERROR_INVALID_PARAMETER:     // 87 (\\?\Volume{...} GUIDs that vanished between enumeration and query)
        case ERROR_DEVICE_NOT_CONNECTED:  // 1167
          unreadable = true;
          drive.is_mounted = false;
          clear_flags(drive_container::df_mounted | drive_container::df_readable | drive_container::df_writable);
          return;
        case ERROR_ACCESS_DENIED:  // 5
          unreadable = true;
          clear_flags(drive_container::df_readable | drive_container::df_writable);
          return;
        default:
          // Unknown error: log it (so it can be diagnosed) but do not call
          // context->error which would abort evaluation of every other drive.
          NSC_LOG_ERROR_STD("Failed to get size for " + utf8::cvt<std::string>(drv) + ": " + error::lookup::last_error(err));
          unreadable = true;
          drive.is_mounted = false;
          clear_flags(drive_container::df_mounted | drive_container::df_readable);
          return;
      }
    }
    has_size = true;
    user_free = freeBytesAvailableToCaller.QuadPart;
    total_free = totalNumberOfFreeBytes.QuadPart;
    drive_size = totalNumberOfBytes.QuadPart;
  }

  // Trend keywords. full_in projects from the current free space, so it pulls
  // the (lazy) GetDiskFreeSpaceEx numbers; rate/span/samples come from the
  // history alone.
  boost::optional<long long> get_full_in(parsers::where::evaluation_context context) {
    if (is_total_) return trend_total_.full_in;
    get_size(context);
    return drive_trend::full_in(trend_, total_free, drive_size);
  }
  boost::optional<long long> get_rate() const {
    if (is_total_) return trend_total_.rate;
    return drive_trend::rate_per_day(trend_);
  }
  long long get_trend_span() const { return is_total_ ? trend_total_.span : trend_.span; }
  long long get_trend_samples() const { return is_total_ ? trend_total_.samples : trend_.samples; }
  std::string get_full_in_human(parsers::where::evaluation_context context) { return drive_trend::format_full_in(get_full_in(context)); }
  std::string get_rate_human(parsers::where::evaluation_context context) const { return drive_trend::format_rate(get_rate(), context->get_number_format()); }
  boost::optional<long long> get_used_change_1h() const { return is_total_ ? changes_total_.change_1h : changes_.change_1h; }
  boost::optional<long long> get_used_change_24h() const { return is_total_ ? changes_total_.change_24h : changes_.change_24h; }
  std::string get_used_change_1h_human(parsers::where::evaluation_context context) const {
    return used_history::format_change(get_used_change_1h(), context->get_number_format());
  }
  std::string get_used_change_24h_human(parsers::where::evaluation_context context) const {
    return used_history::format_change(get_used_change_24h(), context->get_number_format());
  }

  void append(std::shared_ptr<filter_obj> other) {
    user_free += other->user_free;
    total_free += other->total_free;
    drive_size += other->drive_size;
    trend_total_.append(drive_trend::full_in(other->trend_, other->total_free, other->drive_size), drive_trend::rate_per_day(other->trend_),
                        other->trend_.span, other->trend_.samples);
    changes_total_.append(other->changes_);
  }
  void make_total() {
    has_size = true;
    has_type = true;
    is_total_ = true;
    total_free = 0;
    user_free = 0;
    drive_size = 0;
    drive_type = drive_type_total;
  }
};

parsers::where::node_type calculate_total_used(std::shared_ptr<filter_obj> object, parsers::where::evaluation_context context,
                                               parsers::where::node_type subject) {
  parsers::where::helpers::read_arg_type value = parsers::where::helpers::read_arguments(context, subject, "%");
  double number = value.get<1>();
  std::string unit = value.get<2>();

  if (unit == "%") {
    number = (static_cast<double>(object->get_drive_size(context)) * number) / 100.0;
  } else {
    number = parsers::where::helpers::apply_byte_unit(context, number, unit);
  }
  return parsers::where::factory::create_int(str::to_int64_saturating(number));
}

parsers::where::node_type calculate_user_used(std::shared_ptr<filter_obj> object, parsers::where::evaluation_context context,
                                              parsers::where::node_type subject) {
  parsers::where::helpers::read_arg_type value = parsers::where::helpers::read_arguments(context, subject, "%");
  double number = value.get<1>();
  std::string unit = value.get<2>();

  if (unit == "%") {
    number = (static_cast<double>(object->get_user_free(context)) * number) / 100.0;
  } else {
    number = parsers::where::helpers::apply_byte_unit(context, number, unit);
  }
  return parsers::where::factory::create_int(str::to_int64_saturating(number));
}
int do_convert_type(const std::string &keyword) {
  if (keyword == "fixed") return DRIVE_FIXED;
  if (keyword == "cdrom") return DRIVE_CDROM;
  if (keyword == "removable") return DRIVE_REMOVABLE;
  if (keyword == "remote") return DRIVE_REMOTE;
  if (keyword == "ramdisk") return DRIVE_RAMDISK;
  if (keyword == "unknown") return DRIVE_UNKNOWN;
  if (keyword == "no_root_dir") return DRIVE_NO_ROOT_DIR;
  if (keyword == "total") return drive_type_total;
  return -1;
}
parsers::where::node_type convert_type(std::shared_ptr<filter_obj> object, parsers::where::evaluation_context context, parsers::where::node_type subject) {
  std::string keyword = subject->get_string_value(context);
  boost::to_lower(keyword);
  int type = do_convert_type(keyword);
  if (type == -1) {
    context->error("Failed to convert type: " + keyword);
    return parsers::where::factory::create_false();
  }
  return parsers::where::factory::create_int(type);
}

long long get_zero() { return 0; }

// Test seam: round-trip a filesystem name through drive_container + filter_obj.
// Pinned via an extern declaration in check_drive_test.cpp so that the
// `filesystem`/`fs` filter keyword's wiring (struct field -> getter) can be
// verified without exposing the full types.
std::string filter_obj_filesystem_for_test(const std::string &fs) {
  drive_container dc("id", "C:\\", "name", fs, true, 0, drive_container::df_none);
  filter_obj obj(dc);
  return obj.get_filesystem();
}
typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj>> native_context;
struct filter_obj_handler : public native_context {
  static const parsers::where::value_type type_custom_total_used = parsers::where::type_custom_int_1;
  static const parsers::where::value_type type_custom_total_free = parsers::where::type_custom_int_2;
  static const parsers::where::value_type type_custom_user_used = parsers::where::type_custom_int_3;
  static const parsers::where::value_type type_custom_user_free = parsers::where::type_custom_int_4;
  static const parsers::where::value_type type_custom_full_in = parsers::where::type_custom_int_5;
  // Seconds: the documented `trend_span < 1h` (as a plain int the unit was
  // refused and the threshold compared against 0).
  static const parsers::where::value_type type_custom_trend_span = parsers::where::type_custom_int_6;
  static const parsers::where::value_type type_custom_type = parsers::where::type_custom_int_9;

  filter_obj_handler() {
    registry_.add_string_var("name", &filter_obj::get_name, "Descriptive name of drive")
        .add_string_var("id", &filter_obj::get_id, "Drive or id of drive")
        .add_string_var("drive", &filter_obj::get_drive, "Technical name of drive")
        .add_string_var("letter", &filter_obj::get_letter, "Letter the drive is mountedd on")
        .add_string_var("flags", &filter_obj::get_flags, "String representation of flags")
        .add_string_var("drive_or_id", &filter_obj::get_drive_or_id, "Drive letter if present if not use id")
        .add_string_var("drive_or_name", &filter_obj::get_drive_or_name, "Drive letter if present if not use name")
        // Filesystem name (e.g. "NTFS", "FAT32", "exFAT", "ReFS"). `fs` is a
        // shorthand alias for the same value. Use `like` for case-insensitive
        // matching since the OS reports uppercase ("NTFS").
        .add_string_var("filesystem", &filter_obj::get_filesystem, "Filesystem name as reported by the OS (e.g. NTFS, FAT32, exFAT, ReFS)")
        .add_string_var("fs", &filter_obj::get_filesystem, "Shorthand alias for filesystem");
    // clang-format off
    registry_.add_int_legacy()
      ("free", type_custom_total_free, &filter_obj::get_total_free, "Shorthand for total_free (Number of free bytes)")
        .add_scaled_byte([] (auto _ignored1, auto _ignored2) { return get_zero(); }, &filter_obj::get_drive_size, "", " free")
        .add_percentage(&filter_obj::get_drive_size, "", " free %")
      ("total_free", type_custom_total_free, &filter_obj::get_total_free, "Number of free bytes")
        .add_scaled_byte([] (auto _ignored1, auto _ignored2) { return get_zero(); }, &filter_obj::get_drive_size, "", " free")
        .add_percentage(&filter_obj::get_drive_size, "", " free %")
      ("user_free", type_custom_user_free, &filter_obj::get_user_free, "Free space available to user (which runs NSClient++)")
        .add_scaled_byte([] (auto _ignored1, auto _ignored2) { return get_zero(); }, &filter_obj::get_drive_size, "", " user free")
        .add_percentage(&filter_obj::get_drive_size, "", " user free %")
      ("size", parsers::where::type_size, &filter_obj::get_drive_size, "Total size of drive")
      ("total_used", type_custom_total_used, &filter_obj::get_total_used, "Number of used bytes")
        .add_scaled_byte([] (auto _ignored1, auto _ignored2) { return get_zero(); }, &filter_obj::get_drive_size, "", " used")
        .add_percentage(&filter_obj::get_drive_size, "", " used %")
      ("used", type_custom_total_used, &filter_obj::get_total_used, "Number of used bytes")
        .add_scaled_byte([] (auto _ignored1, auto _ignored2) { return get_zero(); }, &filter_obj::get_drive_size, "", " used")
        .add_percentage(&filter_obj::get_drive_size, "", " used %")
      ("user_used", type_custom_user_used, &filter_obj::get_user_used, "Number of used bytes (related to user)")
        .add_scaled_byte([] (auto _ignored1, auto _ignored2) { return get_zero(); }, &filter_obj::get_drive_size, "", " user used")
        .add_percentage(&filter_obj::get_drive_size, "", " user used %")
      ("type", type_custom_type, &filter_obj::get_type, "Type of drive")
      ("free_pct", &filter_obj::get_total_free_pct, "Shorthand for total_free_pct (% free space)")
      ("total_free_pct", &filter_obj::get_total_free_pct, "% free space")
      ("user_free_pct", type_custom_user_free, &filter_obj::get_user_free_pct, "% free space available to user")
      ("used_pct", &filter_obj::get_total_used_pct, "Shorthand for total_used_pct (% used space)")
      ("total_used_pct", &filter_obj::get_total_used_pct, "% used space")
      ("user_used_pct", type_custom_user_used, &filter_obj::get_user_used_pct, "% used space available to user")
      ("mounted", parsers::where::type_int, &filter_obj::get_is_mounted, "Check if a drive is mounted")
      ("removable", &filter_obj::get_removable, "1 (true) if drive is removable")
      ("hotplug", &filter_obj::get_hotplug, "1 (true) if drive is hotplugable")
      //("mounted", &filter_obj::get_mounted, "1 (true) if drive is mounted")
      ("readable", &filter_obj::get_readable, "1 (true) if drive is readable")
      ("writable", &filter_obj::get_writable, "1 (true) if drive is writable")
      ("erasable", &filter_obj::get_erasable, "1 (true) if drive is erasable")
      ("media_type", &filter_obj::get_media_type, "Get the media type")
    ;
    // clang-format on

    // Trend keywords (fed by the CheckDisk collector's used-space history).
    // full_in/rate are optional numbers: no value (and no perfdata) until a
    // trend exists; the no-value string is the presence test
    // (full_in = 'never', rate = 'unknown').
    registry_
        .add_optional_int_var_w_context(
            "full_in", type_custom_full_in, [](std::shared_ptr<filter_obj> obj, parsers::where::evaluation_context context) { return obj->get_full_in(context); },
            "never",
            "Estimated seconds until the drive is full at the current growth rate, projected from the current free space. Thresholds take durations "
            "(full_in < 12h, full_in < 5d); renders as a duration ('3d 04:00'), or 'never' (and no threshold fires) while the drive is shrinking or "
            "no trend exists yet. Window set by trend-window (default 24h)")
        .add_int_perf("s", "", " full_in");
    registry_
        .add_optional_int_var(
            "rate", [](std::shared_ptr<filter_obj> obj) { return obj->get_rate(); }, "unknown",
            "Growth of used space in bytes/day over the trend window, signed (negative = emptying); renders auto-scaled ('12.3MB/day'), or 'unknown' "
            "until enough history exists")
        .add_int_perf("", "", " rate");
    registry_
        .add_int_var(
            "trend_span", type_custom_trend_span, [](std::shared_ptr<filter_obj> obj) { return obj->get_trend_span(); },
            "Seconds of history behind the trend estimate (0 = no data); use e.g. warn=trend_span < 1h to assert data sufficiency")
        .no_perf();
    registry_
        .add_int_var("trend_samples", [](std::shared_ptr<filter_obj> obj) { return obj->get_trend_samples(); },
                     "Number of samples behind the trend estimate")
        .no_perf();
    // The hour and day change in used space (fed by the collector's
    // used-space history): optional, like rate - `unknown` and no perfdata
    // until a sample a full window old exists, and never in client mode.
    registry_
        .add_optional_int_var(
            "used_change_1h", parsers::where::type_size, [](std::shared_ptr<filter_obj> obj) { return obj->get_used_change_1h(); }, "unknown",
            "Change in used bytes over the last hour, signed (negative = space was freed), as of the collector's last sample: the latest reading minus "
            "the newest one at least an hour old (so it covers 60 to 70 minutes). Renders auto-scaled with a sign ('+1.5GB'), or 'unknown' - and no "
            "threshold fires - until the collector has a sample an hour old (an hour after the agent started, or the drive appeared or changed size); "
            "always unknown without the collector. Thresholds take size units: used_change_1h > 1G")
        .add_int_perf("B", "", " used_change_1h");
    registry_
        .add_optional_int_var(
            "used_change_24h", parsers::where::type_size, [](std::shared_ptr<filter_obj> obj) { return obj->get_used_change_24h(); }, "unknown",
            "Change in used bytes over the last 24 hours, signed (negative = space was freed): the latest reading minus the newest one at least a day "
            "old (so it covers 24 to 26 hours). 'unknown' - and no threshold fires - until the collector has a sample a day old. Thresholds take size "
            "units: used_change_24h > 10G")
        .add_int_perf("B", "", " used_change_24h");

    registry_.add_human_string_context("free", &filter_obj::get_total_free_human, "")
        .add_human_string_context("total_free", &filter_obj::get_total_free_human, "")
        .add_human_string_context("user_free", &filter_obj::get_user_free_human, "")
        .add_human_string_context("size", &filter_obj::get_drive_size_human, "")
        .add_human_string_context("total_used", &filter_obj::get_total_used_human, "")
        .add_human_string_context("used", &filter_obj::get_total_used_human, "")
        .add_human_string_context("user_used", &filter_obj::get_user_used_human, "")
        .add_human_string_context("type", &filter_obj::get_type_as_string, "")
        // Issue #595: render percentages with two decimals via human-string
        // (filter expressions still get the rounded integer above).
        .add_human_string_context("free_pct", &filter_obj::get_total_free_pct_human, "")
        .add_human_string_context("total_free_pct", &filter_obj::get_total_free_pct_human, "")
        .add_human_string_context("user_free_pct", &filter_obj::get_user_free_pct_human, "")
        .add_human_string_context("used_pct", &filter_obj::get_total_used_pct_human, "")
        .add_human_string_context("total_used_pct", &filter_obj::get_total_used_pct_human, "")
        .add_human_string_context("user_used_pct", &filter_obj::get_user_used_pct_human, "")
        .add_human_string_context("full_in", &filter_obj::get_full_in_human, "")
        .add_human_string_context("rate", &filter_obj::get_rate_human, "")
        .add_human_string_context("used_change_1h", &filter_obj::get_used_change_1h_human, "")
        .add_human_string_context("used_change_24h", &filter_obj::get_used_change_24h_human, "");

    registry_.add_converter(type_custom_trend_span, &duration_keyword::parse_duration<std::shared_ptr<filter_obj>>);
    registry_.add_converter(type_custom_total_free, &calculate_total_used)
        .add_converter(type_custom_total_used, &calculate_total_used)
        .add_converter(type_custom_user_free, &calculate_user_used)
        .add_converter(type_custom_user_used, &calculate_user_used)
        .add_converter(type_custom_full_in,
                       [](std::shared_ptr<filter_obj>, parsers::where::evaluation_context context, parsers::where::node_type subject) {
                         return drive_trend::parse_time_node(context, subject);
                       })
        .add_converter(type_custom_type, &convert_type);

    // Byte-valued keywords with no arithmetic in the grammar: without these a
    // template can only print the raw count, and there is no way at all to ask
    // for a fixed unit or a different precision (#1392, #1428).
    parsers::where::format_functions::register_format_functions(registry_);
  }
};

typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter_type;

class volume_helper {
  typedef HANDLE(WINAPI *typeFindFirstVolumeW)(__out_ecount(cchBufferLength) LPWSTR lpszVolumeName, __in DWORD cchBufferLength);
  typedef BOOL(WINAPI *typeFindNextVolumeW)(__inout HANDLE hFindVolume, __out_ecount(cchBufferLength) LPWSTR lpszVolumeName, __in DWORD cchBufferLength);
  typedef HANDLE(WINAPI *typeFindFirstVolumeMountPointW)(__in LPCWSTR lpszRootPathName, __out_ecount(cchBufferLength) LPWSTR lpszVolumeMountPoint,
                                                         __in DWORD cchBufferLength);
  typedef BOOL(WINAPI *typeFindNextVolumeMountPointW)(__inout HANDLE hFindVolume, __out_ecount(cchBufferLength) LPWSTR lpszVolumeName,
                                                      __in DWORD cchBufferLength);
  typedef BOOL(WINAPI *typeGetVolumeNameForVolumeMountPointW)(__in LPCWSTR lpszVolumeMountPoint, __out_ecount(cchBufferLength) LPWSTR lpszVolumeName,
                                                              __in DWORD cchBufferLength);
  typedef BOOL(WINAPI *typeGetVolumeInformationByHandleW)(_In_ HANDLE hFile, _Out_opt_ LPWSTR lpVolumeNameBuffer, _In_ DWORD nVolumeNameSize,
                                                          _Out_opt_ LPDWORD lpVolumeSerialNumber, _Out_opt_ LPDWORD lpMaximumComponentLength,
                                                          _Out_opt_ LPDWORD lpFileSystemFlags, _Out_opt_ LPWSTR lpFileSystemNameBuffer,
                                                          _In_ DWORD nFileSystemNameSize);
  typedef BOOL(WINAPI *typeGetVolumePathNamesForVolumeNameW)(_In_ LPCTSTR lpszVolumeName, _Out_ LPTSTR lpszVolumePathNames, _In_ DWORD cchBufferLength,
                                                             _Out_ PDWORD lpcchReturnLength);

  typeFindFirstVolumeW ptrFindFirstVolumeW;
  typeFindNextVolumeW ptrFindNextVolumeW;
  typeFindFirstVolumeMountPointW ptrFindFirstVolumeMountPointW;
  typeFindNextVolumeMountPointW ptrFindNextVolumeMountPointW;
  typeGetVolumeNameForVolumeMountPointW ptrGetVolumeNameForVolumeMountPointW;
  typeGetVolumeInformationByHandleW ptrGetVolumeInformationByHandleW;
  typeGetVolumePathNamesForVolumeNameW ptrGetVolumePathNamesForVolumeNameW;
  HMODULE hLib;

 public:
  typedef std::map<std::string, std::string> map_type;

 public:
  volume_helper()
      : ptrFindFirstVolumeW(NULL),
        ptrFindNextVolumeW(NULL),
        ptrFindFirstVolumeMountPointW(NULL),
        ptrFindNextVolumeMountPointW(NULL),
        ptrGetVolumeNameForVolumeMountPointW(NULL),
        ptrGetVolumeInformationByHandleW(NULL),
        ptrGetVolumePathNamesForVolumeNameW(NULL) {
    hLib = ::LoadLibrary(L"KERNEL32");
    if (hLib) {
      ptrFindFirstVolumeW = (typeFindFirstVolumeW)::GetProcAddress(hLib, "FindFirstVolumeW");
      ptrFindNextVolumeW = (typeFindNextVolumeW)::GetProcAddress(hLib, "FindNextVolumeW");
      ptrFindFirstVolumeMountPointW = (typeFindFirstVolumeMountPointW)::GetProcAddress(hLib, "FindFirstVolumeMountPointW");
      ptrFindNextVolumeMountPointW = (typeFindNextVolumeMountPointW)::GetProcAddress(hLib, "FindNextVolumeMountPointW");
      ptrGetVolumeNameForVolumeMountPointW = (typeGetVolumeNameForVolumeMountPointW)::GetProcAddress(hLib, "GetVolumeNameForVolumeMountPointW");
      ptrGetVolumeInformationByHandleW = (typeGetVolumeInformationByHandleW)::GetProcAddress(hLib, "GetVolumeInformationByHandleW");
      ptrGetVolumePathNamesForVolumeNameW = (typeGetVolumePathNamesForVolumeNameW)::GetProcAddress(hLib, "GetVolumePathNamesForVolumeNameW");
    }
  }

  ~volume_helper() {}

  HANDLE FindFirstVolume(std::wstring &volume) {
    if (ptrFindFirstVolumeW == NULL) return INVALID_HANDLE_VALUE;
    hlp::tchar_buffer buffer(1024);
    HANDLE h = ptrFindFirstVolumeW(buffer.get(), static_cast<DWORD>(buffer.size()));
    if (h != INVALID_HANDLE_VALUE) volume = buffer.get();
    return h;
  }
  BOOL FindNextVolume(HANDLE hVolume, std::wstring &volume) {
    if (ptrFindFirstVolumeW == NULL || hVolume == INVALID_HANDLE_VALUE) return FALSE;
    hlp::tchar_buffer buffer(1024);
    BOOL r = ptrFindNextVolumeW(hVolume, buffer.get(), static_cast<DWORD>(buffer.size()));
    if (r) volume = buffer.get();
    return r;
  }

  HANDLE FindFirstVolumeMountPoint(std::wstring &root, std::wstring &volume) {
    if (ptrFindFirstVolumeMountPointW == NULL) return INVALID_HANDLE_VALUE;
    hlp::tchar_buffer buffer(1024);
    HANDLE h = ptrFindFirstVolumeMountPointW(root.c_str(), buffer.get(), static_cast<DWORD>(buffer.size()));
    if (h != INVALID_HANDLE_VALUE) volume = buffer.get();
    return h;
  }
  BOOL FindNextVolumeMountPoint(HANDLE hVolume, std::wstring &volume) {
    if (ptrFindNextVolumeMountPointW == NULL || hVolume == INVALID_HANDLE_VALUE) return FALSE;
    hlp::tchar_buffer buffer(1024);
    BOOL r = ptrFindNextVolumeMountPointW(hVolume, buffer.get(), static_cast<DWORD>(buffer.size()));
    if (r) volume = buffer.get();
    return r;
  }

  void GetVolumeInformationByHandle(HANDLE hVolume, std::wstring &name, std::wstring &fs) {
    if (ptrGetVolumeInformationByHandleW == NULL || hVolume == INVALID_HANDLE_VALUE) return;
    hlp::tchar_buffer volumeName(1024);
    hlp::tchar_buffer fileSysName(1024);
    DWORD maximumComponentLength, fileSystemFlags;

    if (!ptrGetVolumeInformationByHandleW(hVolume, volumeName.get(), static_cast<DWORD>(volumeName.size()), NULL, &maximumComponentLength, &fileSystemFlags,
                                          fileSysName.get(), static_cast<DWORD>(fileSysName.size()))) {
      NSC_LOG_ERROR("Failed to get volume information: " + error::lookup::last_error());
    } else {
      name = volumeName.get();
      fs = fileSysName.get();
    }
  }

  bool getVolumeInformation(std::wstring volume, std::wstring &name, std::wstring &fs, unsigned long long &type, drive_container::drive_flags &flags) {
    hlp::tchar_buffer volumeName(1024);
    hlp::tchar_buffer fileSysName(1024);
    DWORD maximumComponentLength, fileSystemFlags;
    type = 0;
    std::wstring vfile = volume;
    if (!vfile.empty() && vfile.back() == L'\\') vfile.pop_back();

    HANDLE hDevice = CreateFile(vfile.c_str(), 0, 0, 0, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, 0);
    if (hDevice != INVALID_HANDLE_VALUE) {
      DWORD ReturnedSize;
      STORAGE_HOTPLUG_INFO Info = {0};

      if (DeviceIoControl(hDevice, IOCTL_STORAGE_GET_HOTPLUG_INFO, 0, 0, &Info, sizeof(Info), &ReturnedSize, NULL)) {
        if (Info.MediaRemovable) flags |= drive_container::df_removable;
        if (Info.DeviceHotplug) flags |= drive_container::df_hotplug;
      }

      hlp::buffer<TCHAR, GET_MEDIA_TYPES *> mediaType(2048);
      DWORD err = 0;
      while (DeviceIoControl(hDevice, IOCTL_STORAGE_GET_MEDIA_TYPES_EX, 0, 0, mediaType.get(), static_cast<DWORD>(mediaType.size()), &ReturnedSize, NULL) ==
                 FALSE &&
             (err = GetLastError()) == ERROR_INSUFFICIENT_BUFFER) {
        mediaType.resize(mediaType.size() * 2);
      }

      if (err == 0 && mediaType.get()->MediaInfoCount > 0) {
        DWORD Characteristics = 0;
        // Supports: Disk, CD, DVD
        type = mediaType.get()->DeviceType;
        if (mediaType.get()->DeviceType == FILE_DEVICE_DISK || mediaType.get()->DeviceType == FILE_DEVICE_CD_ROM ||
            mediaType.get()->DeviceType == FILE_DEVICE_DVD) {
          if (Info.MediaRemovable) {
            Characteristics = mediaType.get()->MediaInfo[0].DeviceSpecific.RemovableDiskInfo.MediaCharacteristics;
          } else {
            Characteristics = mediaType.get()->MediaInfo[0].DeviceSpecific.DiskInfo.MediaCharacteristics;
          }

          if (Characteristics & MEDIA_CURRENTLY_MOUNTED) flags |= drive_container::df_mounted;
          if (Characteristics & (MEDIA_READ_ONLY | MEDIA_READ_WRITE)) flags |= drive_container::df_readable;
          if (((Characteristics & MEDIA_READ_WRITE) != 0 || (Characteristics & MEDIA_WRITE_ONCE) != 0) && (Characteristics & MEDIA_WRITE_PROTECTED) == 0 &&
              (Characteristics & MEDIA_READ_ONLY) == 0)
            flags |= drive_container::df_writable;
          if (Characteristics & MEDIA_ERASEABLE) flags |= drive_container::df_erasable;
        }
      }

      CloseHandle(hDevice);
    }

    if (!GetVolumeInformation(volume.c_str(), volumeName.get(), static_cast<DWORD>(volumeName.size()), NULL, &maximumComponentLength, &fileSystemFlags,
                              fileSysName.get(), static_cast<DWORD>(fileSysName.size()))) {
      DWORD dwErr = GetLastError();
      if (dwErr == ERROR_PATH_NOT_FOUND) return false;
      if (dwErr != ERROR_NOT_READY) name = L"Failed to get volume information " + volume + L": " + utf8::cvt<std::wstring>(error::lookup::last_error());
    } else {
      name = volumeName.get();
      fs = fileSysName.get();
    }
    return true;
  }

  std::list<std::wstring> GetVolumePathNamesForVolumeName(std::wstring volume) {
    std::list<std::wstring> ret;
    if (ptrGetVolumePathNamesForVolumeNameW == NULL) return ret;
    hlp::tchar_buffer buffer(1024);
    DWORD returnLen = 0;
    if (!ptrGetVolumePathNamesForVolumeNameW(volume.c_str(), buffer.get(), static_cast<DWORD>(buffer.size()), &returnLen)) {
      NSC_LOG_ERROR("Failed to get mountpoints: " + error::lookup::last_error());
      return ret;
    } else {
      DWORD last = 0;
      for (DWORD i = 0; i < returnLen; i++) {
        if (buffer[i] == 0) {
          std::wstring item = buffer.get(last);
          if (!item.empty()) ret.push_back(item);
          last = i + 1;
        }
      }
      return ret;
    }
  }

  bool GetVolumeNameForVolumeMountPoint(std::wstring volumeMountPoint, std::wstring &volumeName) {
    hlp::tchar_buffer buffer(1024);
    if (ptrGetVolumeNameForVolumeMountPointW == nullptr) return false;
    if (ptrGetVolumeNameForVolumeMountPointW(volumeMountPoint.c_str(), buffer.get(), static_cast<DWORD>(buffer.size()))) {
      volumeName = buffer;
      return true;
    }
    return false;
  }
  std::wstring GetVolumeNameForVolumeMountPoint(std::wstring volumeMountPoint) {
    std::wstring volumeName;
    GetVolumeNameForVolumeMountPoint(volumeMountPoint, volumeName);
    return volumeName;
  }

  std::list<std::wstring> find_mount_points(std::wstring &root, std::wstring &name) {
    std::list<std::wstring> ret;
    std::wstring volume;
    HANDLE hVol = FindFirstVolumeMountPoint(root, volume);
    if (hVol == INVALID_HANDLE_VALUE) {
      DWORD dwErr = GetLastError();
      if (dwErr != ERROR_NO_MORE_FILES && dwErr != ERROR_ACCESS_DENIED)
        NSC_LOG_ERROR_STD("Failed to enumerate volumes " + utf8::cvt<std::string>(name) + ": " + error::lookup::last_error(dwErr));
      return ret;
    }
    BOOL bFlag = TRUE;
    while (bFlag) {
      ret.push_back(volume);
      bFlag = FindNextVolumeMountPoint(hVol, volume);
    }
    // A find handle is closed by its own close function, not CloseHandle.
    FindVolumeMountPointClose(hVol);
    return ret;
  }

  std::list<drive_container> get_volumes() {
    std::list<drive_container> ret;
    std::wstring volume;
    HANDLE hVol = FindFirstVolume(volume);
    if (hVol == INVALID_HANDLE_VALUE) {
      NSC_LOG_ERROR_STD("Failed to enumerate volumes");
      return ret;
    }
    BOOL bFlag = TRUE;
    while (bFlag) {
      std::wstring name, fs;
      unsigned long long type;
      drive_container::drive_flags flags = drive_container::df_none;
      const bool is_valid = getVolumeInformation(volume, name, fs, type, flags);

      bool found_mp = false;
      const std::string title = utf8::cvt<std::string>(name);
      const std::string fs_name = utf8::cvt<std::string>(fs);
      for (const std::wstring &s : GetVolumePathNamesForVolumeName(volume)) {
        ret.emplace_back(utf8::cvt<std::string>(volume), utf8::cvt<std::string>(s), title, fs_name, true, type, flags);
        found_mp = true;
      }
      if (!found_mp && is_valid) ret.emplace_back(utf8::cvt<std::string>(volume), "", title, fs_name, false, type, flags);
      bFlag = FindNextVolume(hVol, volume);
    }
    FindVolumeClose(hVol);
    return ret;
  }
};

void add_missing(std::list<drive_container> &drives, std::vector<std::string> &exclude_drives, const drive_container &drive) {
  if (!drive.letter.empty()) {
    if (std::find(exclude_drives.begin(), exclude_drives.end(), drive.letter) == exclude_drives.end()) {
      drives.push_back(drive);
      exclude_drives.push_back(drive.letter);
    }
  } else if (!drive.id.empty()) {
    if (std::find(exclude_drives.begin(), exclude_drives.end(), drive.id) == exclude_drives.end()) {
      drives.push_back(drive);
      exclude_drives.push_back(drive.id);
    }
  } else {
    drives.push_back(drive);
  }
}
void find_all_volumes(std::list<drive_container> &drives, std::vector<std::string> &exclude_drives, volume_helper helper) {
  for (const drive_container &d : helper.get_volumes()) {
    add_missing(drives, exclude_drives, d);
  }
}

drive_container get_dc_from_string(const std::wstring &folder, volume_helper &helper) {
  std::wstring volume = helper.GetVolumeNameForVolumeMountPoint(folder);
  unsigned long long type = 0;
  std::string title;
  std::string fs_name;
  drive_container::drive_flags flags = drive_container::df_none;
  if (!volume.empty()) {
    std::wstring wtitle, wfs;
    helper.getVolumeInformation(volume, wtitle, wfs, type, flags);
    title = utf8::cvt<std::string>(wtitle);
    fs_name = utf8::cvt<std::string>(wfs);
  }
  return drive_container(utf8::cvt<std::string>(volume), utf8::cvt<std::string>(folder), title, fs_name, true, type, flags);
}
void find_all_drives(std::list<drive_container> &drives, std::vector<std::string> &exclude_drives, volume_helper &helper) {
  const DWORD bufSize = GetLogicalDriveStrings(0, nullptr) + 5;
  const hlp::tchar_buffer buffer(bufSize);

  // A result at or past the buffer size is a required size, not a fill.
  const DWORD filled = GetLogicalDriveStrings(bufSize, buffer.get());
  if (filled > 0 && filled < bufSize) {
    for (std::size_t i = 0; i < buffer.size();) {
      std::wstring drv = buffer.get(i);
      if (drv.empty()) break;
      const std::string drive = utf8::cvt<std::string>(drv);
      if (std::find(exclude_drives.begin(), exclude_drives.end(), drive) == exclude_drives.end()) {
        add_missing(drives, exclude_drives, get_dc_from_string(drv, helper));
      }
      i += drv.size() + 1;
    }
  } else
    throw nsclient::nsclient_exception("Failed to get volume list: " + error::lookup::last_error());
}

std::list<drive_container> find_drives(std::vector<std::string> drives, std::vector<std::string> &not_found) {
  volume_helper helper;
  std::list<drive_container> ret;
  std::vector<std::string> found_drives;
  for (const std::string &d : drives) {
    if (d == "all-volumes" || d == "volumes") {
      find_all_volumes(ret, found_drives, helper);
    } else if (d == "all-drives" || d == "drives") {
      find_all_drives(ret, found_drives, helper);
    } else if (d == "all" || d == "*") {
      find_all_volumes(ret, found_drives, helper);
      find_all_drives(ret, found_drives, helper);
    } else {
      std::wstring drive = utf8::cvt<std::wstring>(d);
      if (d.length() == 1) drive = drive + L":";
      // Validate the drive actually exists before adding it. Without this an
      // explicitly requested but non-existent drive would silently produce
      // "OK" with size/used/free all reported as 0.
      std::wstring probe = drive;
      if (probe.empty() || probe.back() != L'\\') probe += L"\\";
      const UINT dt = GetDriveType(probe.c_str());
      if (dt == DRIVE_NO_ROOT_DIR) {
        not_found.push_back(d);
        continue;
      }
      ret.push_back(get_dc_from_string(drive, helper));
    }
  }
  return ret;
}
void add_custom_options(po::options_description desc) {}

namespace {
// A drive named as a share, or as a letter mapped to one, makes the agent log
// on to that server: hold each against `remote hosts`. Empty when all pass.
std::string refused_remote_drive(const std::vector<std::string> &drives, const ::check::access::path_policy *remote) {
  if (remote == nullptr) return std::string();
  for (const std::string &d : drives) {
    std::string why;
    const std::string as_path = d.size() == 1 ? d + ":" : d;
    if (remote->refuses_remote_target(as_path, why)) return "Refusing drive '" + d + "': " + why + " (see [/settings/disk] in the configuration)";
  }
  return std::string();
}
}  // namespace

void check_drive::check(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                        const trend_map &trends, const change_map &changes, const ::check::access::path_policy *remote) {
  // `fetch-only` short-circuits the filter machinery and emits one line per
  // mounted volume in `<<<df>>>` format: device fs total_kb used_kb avail_kb pct% mountpoint.
  for (int i = 0; i < request.arguments_size(); i++) {
    const std::string &a = request.arguments(i);
    if (a == "fetch-only" || a == "--fetch-only") {
      std::string body;
      std::vector<std::string> wanted = {"*"};
      std::vector<std::string> not_found;
      for (const drive_container &drive : find_drives(wanted, not_found)) {
        if ((drive.flags & drive_container::df_mounted) != drive_container::df_mounted) continue;
        std::wstring drv(drive.letter.begin(), drive.letter.end());
        if (drv.size() == 1) drv += L":\\";
        ULARGE_INTEGER avail{}, total{}, freeBytes{};
        if (!GetDiskFreeSpaceEx(drv.c_str(), &avail, &total, &freeBytes)) continue;
        const long long total_kb = static_cast<long long>(total.QuadPart / 1024);
        const long long free_kb = static_cast<long long>(freeBytes.QuadPart / 1024);
        const long long used_kb = total_kb - free_kb;
        const long long pct = total_kb > 0 ? (used_kb * 100) / total_kb : 0;
        const std::string fs = drive.fs.empty() ? "unknown" : drive.fs;
        const std::string mp = drive.letter.empty() ? drive.id : drive.letter;
        if (!body.empty()) body += "\n";
        const std::string clean_mp = check_mk_format::sanitize_field(mp);
        body += clean_mp + " " + fs + " " + str::xtos(total_kb) + " " + str::xtos(used_kb) + " " + str::xtos(free_kb) + " " + str::xtos(pct) + "% " + clean_mp;
      }
      nscapi::protobuf::functions::append_simple_query_response_payload(response, "check_drivesize", NSCAPI::query_return_codes::returnOK, body, "");
      return;
    }
  }

  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);
  std::vector<std::string> drives, excludes, require;
  bool ignore_unreadable = false, total = false, only_mounted = false, ignore_missing = false;
  std::string trend_window_str;
  double magic;

  // clang-format off
	filter_type filter;
	filter_helper.add_options("used > 80%", "used > 90%", "mounted = 1", filter.get_filter_syntax(), "unknown");
	filter_helper.add_short_threshold("free", modern_filter::shorthand::below, modern_filter::shorthand::unit_percent, "20", "10");
	filter_helper.add_syntax("${status} ${problem_list}", "${drive_or_name}: ${used}/${size} used", "${drive_or_id}", "%(status): No drives found", "%(status) All %(count) drive(s) are ok");
	filter_helper.get_desc().add_options()
		("drive", po::value<std::vector<std::string>>(&drives),
			"The drives to check.\nMultiple options can be used to check more then one drive or wildcards can be used to indicate multiple drives to check. Examples: drive=c, drive=d:, drive=*, drive=all-volumes, drive=all-drives")
		("ignore-unreadable", po::value<bool>(&ignore_unreadable)->implicit_value(true)->default_value(false),
			"DEPRECATED (manually set filter instead) Ignore drives which are not reachable by the current user.\nFor instance Microsoft Office creates a drive which cannot be read by normal users.")
		("mounted", po::value<bool>(&only_mounted)->implicit_value(true)->default_value(false),
			"DEPRECATED (this is now default) Show only mounted rives i.e. drives which have a mount point.")
		("magic", po::value<double>(&magic), "Magic number for use with scaling drive sizes.")
		("exclude", po::value<std::vector<std::string>>(&excludes), "A list of drives not to check")
		("require", po::value<std::vector<std::string>>(&require),
			"Drives that MUST be present: the check goes CRITICAL if any listed drive is not found, even when scanning wildcards. Alias: mandatory-drives.")
		("mandatory-drives", po::value<std::vector<std::string>>(&require), "Alias for require.")
		("total", po::value<bool>(&total)->implicit_value(true)->default_value(false), "Include the total of all matching drives")
		("ignore-missing", po::value<bool>(&ignore_missing)->implicit_value(true)->default_value(false),
			"Silently skip drives named with drive= that do not exist, instead of failing the whole check. Intended for optional mounts. "
			"Implies empty-state=ok, so a check whose drives are all missing reports OK rather than UNKNOWN (pass empty-state= to choose a different one). "
			"Drives listed in require= are unaffected: those are still CRITICAL when absent, which is the point of listing them.")
		("trend-window", po::value<std::string>(&trend_window_str)->default_value("24h"),
			"Lookback window for the full_in/rate trend keywords (e.g. 2h, 24h, 7d). A long window measures the net growth across cleanup cycles; a short "
			"one catches something filling the disk right now. Bounded by the collector's trend retention (default 7d).")
		;
	add_custom_options(filter_helper.get_desc());
  // clang-format on

  if (!filter_helper.parse_options()) return;

  long long trend_window = 0;
  try {
    trend_window = str::format::stox_as_time_sec<long long>(trend_window_str, "s");
    if (trend_window <= 0) throw std::invalid_argument("must be positive");
  } catch (const std::exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Invalid trend-window '" + trend_window_str + "': " + e.what());
  }
  const long long now = static_cast<long long>(std::time(nullptr));

  // "Ignore missing" only makes sense if a check whose drives are ALL missing
  // is OK too - otherwise the false CRITICAL is merely traded for a false
  // UNKNOWN. Only the default is overridden, so an explicit empty-state= still
  // wins.
  if (ignore_missing && data.empty_state == "unknown") data.empty_state = "ok";

  if (only_mounted) {
    filter_helper.append_all_filters("and", "( mounted = 1  or media_type = 0 )");
  }
  if (ignore_unreadable) {
    filter_helper.append_all_filters("and", " ( mounted = 1 and readable = 1 or media_type = 0)");
  }

  if (!filter_helper.build_filter(filter)) return;

  if (drives.empty()) drives.emplace_back("*");
  if (!total) {
    auto it = std::find(drives.begin(), drives.end(), "total");
    if (it != drives.end()) {
      total = true;
      drives.erase(it);
    }
  }
  std::list<std::string> buffer;
  for (std::string e : excludes) {
    if (e.size() == 1) {
      buffer.push_back(boost::algorithm::to_upper_copy(e));
    }
    if (e.size() == 2 && e[1] == ':') {
      buffer.push_back(boost::algorithm::to_upper_copy(e.substr(0, 1)));
    }
  }
  if (!buffer.empty()) excludes.insert(excludes.end(), buffer.begin(), buffer.end());
  drive_container total_dc("total", "total", "total", "", true, 0, drive_container::df_none);
  std::shared_ptr<filter_obj> total_obj(new filter_obj(total_dc));
  if (total) total_obj->make_total();

  {
    const std::string refusal = refused_remote_drive(drives, remote);
    if (!refusal.empty()) return nscapi::protobuf::functions::set_response_bad(*response, refusal);
  }

  std::vector<std::string> not_found;
  const std::list<drive_container> resolved = find_drives(drives, not_found);
  if (!not_found.empty() && !ignore_missing) {
    std::string msg = "Drive";
    msg += not_found.size() == 1 ? " " : "s ";
    bool first = true;
    for (const std::string &d : not_found) {
      if (!first) msg += ", ";
      msg += d;
      first = false;
    }
    msg += not_found.size() == 1 ? " was not found" : " were not found";
    return nscapi::protobuf::functions::set_response_bad(*response, msg);
  }

  for (const drive_container &drive : resolved) {
    if (std::find(excludes.begin(), excludes.end(), drive.letter) != excludes.end() ||
        std::find(excludes.begin(), excludes.end(), drive.name) != excludes.end() ||
        std::find(excludes.begin(), excludes.end(), drive.letter_only) != excludes.end())
      continue;
    std::shared_ptr<filter_obj> obj(new filter_obj(drive));
    obj->trend_ = drive_trend::compute(drive_trend::lookup_win(trends, drive.letter), now, trend_window);
    if (const used_history::changes *c = drive_trend::lookup_win(changes, drive.letter)) obj->changes_ = *c;
    filter.match(obj);
    if (filter.has_errors()) return nscapi::protobuf::functions::set_response_bad(*response, "Filter processing failed: " + filter.get_errors());
    if (total) {
      obj->get_size(filter.context);
      total_obj->append(obj);
    }
  }
  if (total) {
    filter.match(total_obj);
    if (filter.has_errors()) return nscapi::protobuf::functions::set_response_bad(*response, "Filter processing failed: " + filter.get_errors());
  }

  // Required-drive assertion: a listed drive
  // that was not resolved by the scan makes the whole check CRITICAL, even when
  // the scan itself found no problems. Match by drive letter (with/without the
  // trailing colon), volume label (name) or volume id.
  std::vector<std::string> missing_required;
  for (const std::string &r : require) {
    std::string letter = r;
    if (letter.size() == 2 && letter[1] == ':') letter = letter.substr(0, 1);
    const std::string up_letter = boost::algorithm::to_upper_copy(letter);
    const std::string up_r = boost::algorithm::to_upper_copy(r);
    bool found = false;
    for (const drive_container &drive : resolved) {
      if (boost::algorithm::to_upper_copy(drive.letter_only) == up_letter || boost::algorithm::to_upper_copy(drive.letter) == up_r ||
          boost::algorithm::to_upper_copy(drive.name) == up_r || boost::algorithm::to_upper_copy(drive.id) == up_r) {
        found = true;
        break;
      }
    }
    if (!found) missing_required.push_back(r);
  }

  filter_helper.post_process(filter);

  if (!missing_required.empty()) {
    std::string joined;
    for (const std::string &m : missing_required) {
      if (!joined.empty()) joined += ", ";
      joined += m;
    }
    const std::string msg = "Required drive(s) not found: " + joined;
    response->set_result(PB::Common::ResultCode::CRITICAL);
    if (response->lines_size() > 0)
      response->mutable_lines(0)->set_message(msg + " | " + response->lines(0).message());
    else
      response->add_lines()->set_message(msg);
  }
}

std::vector<storage_facts::volume> storage_facts::gather() {
  std::vector<volume> volumes;
  // The same enumeration as check_drivesize drive=all: every volume, then
  // every logical drive the volume walk did not already name, so a record's
  // id is a value that check accepts as drive=.
  std::vector<std::string> not_found;
  for (const drive_container &drive : find_drives({"all"}, not_found)) {
    // A volume with no path to it (a recovery or EFI partition) has nothing a
    // check can name it by, and nothing an operator reads as "a drive".
    if (drive.letter.empty()) continue;
    volume v;
    v.id = drive.letter;
    v.device = drive.id;
    v.filesystem = drive.fs;
    // volume_helper leaves its failure message where the label would go, and
    // a label that reads "Failed to get volume information" is worse than
    // none.
    if (drive.name.rfind("Failed to get volume information", 0) != 0) v.label = drive.name;
    const std::wstring root = utf8::cvt<std::wstring>(drive.letter);
    const UINT drive_type = GetDriveType(root.c_str());
    v.type = type_to_string(drive_type);
    // Not for a network drive: a disconnected share blocks here for as long
    // as the redirector takes to give up, and this runs on the core's
    // background round where nobody is waiting for the answer.
    if (drive_type != DRIVE_REMOTE) {
      ULARGE_INTEGER available, total, total_free;
      if (GetDiskFreeSpaceEx(root.c_str(), &available, &total, &total_free)) v.size_bytes = total.QuadPart;
    }
    volumes.push_back(v);
  }
  return volumes;
}
