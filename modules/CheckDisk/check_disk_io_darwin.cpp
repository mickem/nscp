// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Disk I/O on macOS, from the IOKit registry.
//
// Every disk the kernel does I/O on - an internal or external drive, a
// mounted disk image - has an IOBlockStorageDriver, whose `Statistics`
// dictionary counts the bytes, the operations and the time spent on them
// since the disk attached; the whole-disk IOMedia right above it carries the
// name (`disk0`). That is where iostat(8) reads, and it needs no privilege.
// The rates are worked out in disk_io_rates.cpp.
//
// What a filesystem is mounted from is rarely such a disk. An APFS volume
// (`disk3s1s1`) is a snapshot of a volume of a container, which is a
// synthesized disk (`disk3`) whose space is a partition (`disk0s2`) of the
// physical one - and only the last has a driver. backing_disk() walks the
// registry up from the mounted device to that driver and names the disk on
// it, which is the key check_disk_health joins space and I/O on.

#include "check_disk_io_darwin.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOBSD.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/storage/IOBlockStorageDriver.h>
#include <IOKit/storage/IOMedia.h>

#include <chrono>
#include <string>
#include <vector>

#include "check_disk_io.hpp"
#include "mount_source.hpp"

namespace {

long long now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

unsigned long long number_in(const CFDictionaryRef dict, const CFStringRef key) {
  const CFTypeRef value = CFDictionaryGetValue(dict, key);
  if (value == nullptr || CFGetTypeID(value) != CFNumberGetTypeID()) return 0;
  long long n = 0;
  if (!CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberLongLongType, &n) || n < 0) return 0;
  return static_cast<unsigned long long>(n);
}

// The BSD name of a registry entry that is a whole disk (not a partition or
// a volume), or empty.
std::string whole_disk_name(const io_registry_entry_t entry) {
  if (!IOObjectConformsTo(entry, kIOMediaClass)) return "";
  std::string name;
  const CFTypeRef whole = IORegistryEntryCreateCFProperty(entry, CFSTR(kIOMediaWholeKey), kCFAllocatorDefault, 0);
  const bool is_whole = whole != nullptr && CFGetTypeID(whole) == CFBooleanGetTypeID() && CFBooleanGetValue(static_cast<CFBooleanRef>(whole));
  if (whole != nullptr) CFRelease(whole);
  if (!is_whole) return "";
  const CFTypeRef bsd = IORegistryEntryCreateCFProperty(entry, CFSTR(kIOBSDNameKey), kCFAllocatorDefault, 0);
  if (bsd != nullptr) {
    char buffer[128] = {0};
    if (CFGetTypeID(bsd) == CFStringGetTypeID() && CFStringGetCString(static_cast<CFStringRef>(bsd), buffer, sizeof(buffer), kCFStringEncodingUTF8))
      name = buffer;
    CFRelease(bsd);
  }
  return name;
}

// The disk a block storage driver serves: the whole-disk media among its
// children. Empty for a driver with nothing in it (an empty card reader).
std::string disk_on_driver(const io_registry_entry_t driver) {
  io_iterator_t children = IO_OBJECT_NULL;
  if (IORegistryEntryGetChildIterator(driver, kIOServicePlane, &children) != KERN_SUCCESS) return "";
  std::string name;
  io_registry_entry_t child = IO_OBJECT_NULL;
  while ((child = IOIteratorNext(children)) != IO_OBJECT_NULL) {
    if (name.empty()) name = whole_disk_name(child);
    IOObjectRelease(child);
  }
  IOObjectRelease(children);
  return name;
}

bool read_statistics(const io_registry_entry_t driver, disk_io_check::rates::counters &out) {
  const CFTypeRef value = IORegistryEntryCreateCFProperty(driver, CFSTR(kIOBlockStorageDriverStatisticsKey), kCFAllocatorDefault, 0);
  if (value == nullptr) return false;
  const bool ok = CFGetTypeID(value) == CFDictionaryGetTypeID();
  if (ok) {
    const CFDictionaryRef stats = static_cast<CFDictionaryRef>(value);
    out.bytes_read = number_in(stats, CFSTR(kIOBlockStorageDriverStatisticsBytesReadKey));
    out.bytes_written = number_in(stats, CFSTR(kIOBlockStorageDriverStatisticsBytesWrittenKey));
    out.reads = number_in(stats, CFSTR(kIOBlockStorageDriverStatisticsReadsKey));
    out.writes = number_in(stats, CFSTR(kIOBlockStorageDriverStatisticsWritesKey));
    out.read_ns = number_in(stats, CFSTR(kIOBlockStorageDriverStatisticsTotalReadTimeKey));
    out.write_ns = number_in(stats, CFSTR(kIOBlockStorageDriverStatisticsTotalWriteTimeKey));
  }
  CFRelease(value);
  return ok;
}

}  // namespace

namespace disk_io_check {

bool darwin_source::read_counters(rates::sample &out) {
  out.clear();
  io_iterator_t drivers = IO_OBJECT_NULL;
  // The matching dictionary is consumed by the call.
  if (IOServiceGetMatchingServices(MACH_PORT_NULL, IOServiceMatching(kIOBlockStorageDriverClass), &drivers) != KERN_SUCCESS) return false;
  io_registry_entry_t driver = IO_OBJECT_NULL;
  while ((driver = IOIteratorNext(drivers)) != IO_OBJECT_NULL) {
    const std::string name = disk_on_driver(driver);
    rates::counters c;
    if (!name.empty() && read_statistics(driver, c)) out[name] = c;
    IOObjectRelease(driver);
  }
  IOObjectRelease(drivers);
  return true;
}

// percent_disk_time is request time here, not busy time: a disk serving
// requests side by side reads 100% while it copes easily, so the default
// asks how long a request takes instead. 20 and 50 ms are where storage is
// struggling and where it has a real problem, whatever the medium.
load_thresholds default_load_thresholds() { return {"total_latency > 20", "total_latency > 50"}; }

// A registry read cannot stall the way a WMI query can, so the stop signal is
// not watched.
bool disk_io_data::fetch(const threads::stop_signal *) {
  rates::sample current;
  if (!darwin_source::read_counters(current)) {
    stored_data_ = false;
    return false;
  }
  const long long t = now_ms();
  // The collector fetches twice in a row when it starts, and a rate over the
  // few milliseconds between the two is noise that would stand for a whole
  // interval. Too soon after the last sample, keep that sample as the
  // baseline and the rows it gave.
  if (prev_time_ms_ > 0 && t >= prev_time_ms_ && static_cast<unsigned long long>(t - prev_time_ms_) < rates::min_wall_ms) {
    stored_data_ = true;
    return true;
  }
  stored_data_ = false;

  rates::sample previous;
  for (const std::map<std::string, std::vector<unsigned long long> >::value_type &p : prev_raw_) {
    if (p.second.size() != 6) continue;
    rates::counters c;
    c.bytes_read = p.second[0];
    c.bytes_written = p.second[1];
    c.reads = p.second[2];
    c.writes = p.second[3];
    c.read_ns = p.second[4];
    c.write_ns = p.second[5];
    previous[p.first] = c;
  }
  const unsigned long long wall_ms = prev_time_ms_ > 0 && t > prev_time_ms_ ? static_cast<unsigned long long>(t - prev_time_ms_) : 0ull;
  const disks_type disks = rates::from_counters(previous, current, wall_ms);

  prev_raw_.clear();
  for (const rates::sample::value_type &c : current) {
    prev_raw_[c.first] = {c.second.bytes_read, c.second.bytes_written, c.second.reads, c.second.writes, c.second.read_ns, c.second.write_ns};
  }
  prev_time_ms_ = t;
  set(disks);
  return true;
}

}  // namespace disk_io_check

namespace disk_device_check {
// Physical-disk device state is a Windows Storage-namespace concept.
devices_type query() { return {}; }
}  // namespace disk_device_check

// The physical disk under a mounted device, by the name its I/O is counted
// under. Empty for anything that is not a device node, and for a device with
// no block storage driver below it, so the row stays space-only.
std::string mount_source::backing_disk(const std::string &device) {
  static const std::string prefix = "/dev/";
  if (device.compare(0, prefix.size(), prefix) != 0) return "";
  const std::string bsd = device.substr(prefix.size());
  if (bsd.empty() || bsd.find('/') != std::string::npos) return "";
  // Both the dictionary and, below, each entry are released as the walk goes.
  io_registry_entry_t entry = IOServiceGetMatchingService(MACH_PORT_NULL, IOBSDNameMatching(MACH_PORT_NULL, 0, bsd.c_str()));
  std::string whole;
  std::string found;
  // A volume is a handful of entries above its driver; the bound is for a
  // registry that loops.
  for (int depth = 0; entry != IO_OBJECT_NULL && depth < 32; ++depth) {
    if (IOObjectConformsTo(entry, kIOBlockStorageDriverClass)) {
      found = whole;
      break;
    }
    const std::string name = whole_disk_name(entry);
    if (!name.empty()) whole = name;
    io_registry_entry_t parent = IO_OBJECT_NULL;
    if (IORegistryEntryGetParentEntry(entry, kIOServicePlane, &parent) != KERN_SUCCESS) parent = IO_OBJECT_NULL;
    IOObjectRelease(entry);
    entry = parent;
  }
  if (entry != IO_OBJECT_NULL) IOObjectRelease(entry);
  return found;
}
