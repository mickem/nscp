// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The macOS SMART reader. There is no pass-through for a drive's own commands
// here: the kernel driver of a drive that has SMART says so with a property
// (`NVMe SMART Capable`, `SMART Capable`) on its registry entry, and offers a
// CFPlugIn that sends the SMART commands on the caller's behalf.
//
// Every whole disk with a block storage driver is a drive. From the driver the
// walk goes up the registry to the entry with the property, which is the
// device or its controller; a disk without one (a virtual disk, a mounted
// image, a USB bridge) is `unsupported` and nothing is sent to it.

#include "smart_source_darwin.hpp"

#include <CoreFoundation/CFPlugInCOM.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOBSD.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/storage/IOBlockStorageDriver.h>
#include <IOKit/storage/IOMedia.h>
#include <IOKit/storage/IOStorageDeviceCharacteristics.h>
#include <IOKit/storage/IOStorageProtocolCharacteristics.h>
#include <IOKit/storage/ata/ATASMARTLib.h>
#include <IOKit/storage/nvme/NVMeSMARTLibExternal.h>
#include <mach/mach_error.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace smart_check {

namespace {

// Owns a reference to a registry entry or an iterator.
struct io_ref {
  io_object_t object;
  explicit io_ref(const io_object_t object = IO_OBJECT_NULL) : object(object) {}
  ~io_ref() { reset(IO_OBJECT_NULL); }
  io_ref(const io_ref &) = delete;
  io_ref &operator=(const io_ref &) = delete;
  void reset(const io_object_t next) {
    if (object != IO_OBJECT_NULL) IOObjectRelease(object);
    object = next;
  }
};

// Owns a CoreFoundation object; may hold none.
struct cf_ref {
  CFTypeRef object;
  explicit cf_ref(const CFTypeRef object) : object(object) {}
  ~cf_ref() {
    if (object != nullptr) CFRelease(object);
  }
  cf_ref(const cf_ref &) = delete;
  cf_ref &operator=(const cf_ref &) = delete;
  bool is(const CFTypeID type) const { return object != nullptr && CFGetTypeID(object) == type; }
};

// One of the interfaces of the SMART plug-in of a registry entry.
template <class T>
struct smart_plugin {
  IOCFPlugInInterface **plugin = nullptr;
  T **table = nullptr;

  smart_plugin() = default;
  ~smart_plugin() {
    if (table != nullptr) (*table)->Release(table);
    if (plugin != nullptr) IODestroyPlugInInterface(plugin);
  }
  smart_plugin(const smart_plugin &) = delete;
  smart_plugin &operator=(const smart_plugin &) = delete;

  IOReturn open(const io_service_t service, const CFUUIDRef type, const CFUUIDRef id) {
    SInt32 score = 0;
    const IOReturn result = IOCreatePlugInInterfaceForService(service, type, kIOCFPlugInInterfaceID, &plugin, &score);
    if (result != kIOReturnSuccess) return result;
    if (plugin == nullptr) return kIOReturnNoResources;
    void *found = nullptr;
    const HRESULT hr = (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(id), &found);
    if (hr != S_OK || found == nullptr) return kIOReturnUnsupported;
    table = static_cast<T **>(found);
    return kIOReturnSuccess;
  }
};

std::string text_of(const cf_ref &value) {
  if (!value.is(CFStringGetTypeID())) return "";
  char buffer[256] = {0};
  if (!CFStringGetCString(static_cast<CFStringRef>(value.object), buffer, sizeof(buffer), kCFStringEncodingUTF8)) return "";
  return detail::trim(buffer);
}

bool is_true(const io_registry_entry_t entry, const CFStringRef key) {
  const cf_ref value(IORegistryEntryCreateCFProperty(entry, key, kCFAllocatorDefault, 0));
  return value.is(CFBooleanGetTypeID()) && CFBooleanGetValue(static_cast<CFBooleanRef>(value.object));
}

// A text in one of the dictionaries a storage device describes itself with,
// from the nearest entry upwards that has the dictionary.
std::string characteristic(const io_registry_entry_t entry, const CFStringRef dictionary, const CFStringRef key) {
  const cf_ref dict(
      IORegistryEntrySearchCFProperty(entry, kIOServicePlane, dictionary, kCFAllocatorDefault, kIORegistryIterateRecursively | kIORegistryIterateParents));
  if (!dict.is(CFDictionaryGetTypeID())) return "";
  const CFTypeRef value = CFDictionaryGetValue(static_cast<CFDictionaryRef>(dict.object), key);
  if (value == nullptr) return "";
  return text_of(cf_ref(CFRetain(value)));
}

// The whole disk a block storage driver serves (`disk0`), or empty for a
// driver with nothing in it (an empty card reader).
std::string disk_on_driver(const io_registry_entry_t driver) {
  io_ref children;
  if (IORegistryEntryGetChildIterator(driver, kIOServicePlane, &children.object) != KERN_SUCCESS) return "";
  io_ref child;
  for (child.reset(IOIteratorNext(children.object)); child.object != IO_OBJECT_NULL; child.reset(IOIteratorNext(children.object))) {
    if (!IOObjectConformsTo(child.object, kIOMediaClass) || !is_true(child.object, CFSTR(kIOMediaWholeKey))) continue;
    const std::string name = text_of(cf_ref(IORegistryEntryCreateCFProperty(child.object, CFSTR(kIOBSDNameKey), kCFAllocatorDefault, 0)));
    if (!name.empty()) return name;
  }
  return "";
}

// The class of the device a block storage driver sits on. It is the only thing
// that gives the disk of a virtual Mac away (AppleVirtIOStorageDevice and its
// kin): that one reports neither a model nor how it is attached.
std::string device_class(const io_registry_entry_t driver) {
  io_ref device;
  if (IORegistryEntryGetParentEntry(driver, kIOServicePlane, &device.object) != KERN_SUCCESS) return "";
  io_name_t name = {0};
  return IOObjectGetClass(device.object, name) == KERN_SUCCESS ? name : "";
}

enum class capability { none, nvme, ata };

// How far above its block storage driver a disk's SMART may be offered: by the
// device (the entry above the driver) or by its controller, which is the next
// one or, with a namespace object between them, the one after. Anything
// further up is another device's - the bus a bridge hangs on - and its health
// is not this disk's.
constexpr int levels_above_driver = 3;

// Walks up from a driver to the entry that offers SMART, which `entry` then
// holds. The property is a boolean, published as true.
capability find_smart(const io_registry_entry_t driver, io_ref &entry) {
  IOObjectRetain(driver);
  entry.reset(driver);
  for (int depth = 0; depth <= levels_above_driver; ++depth) {
    if (is_true(entry.object, CFSTR(kIOPropertyNVMeSMARTCapableKey))) return capability::nvme;
    if (is_true(entry.object, CFSTR(kIOPropertySMARTCapableKey))) return capability::ata;
    io_registry_entry_t parent = IO_OBJECT_NULL;
    if (IORegistryEntryGetParentEntry(entry.object, kIOServicePlane, &parent) != KERN_SUCCESS || parent == IO_OBJECT_NULL) break;
    entry.reset(parent);
  }
  return capability::none;
}

std::string describe(const std::string &what, const IOReturn result) {
  std::ostringstream ss;
  ss << what << " failed: " << mach_error_string(result) << " (0x" << std::hex << static_cast<unsigned>(result) << ")";
  return ss.str();
}

darwin_source::page_observer observer = nullptr;

// Reports a buffer to the observer, if there is one, and hands the result on.
IOReturn seen(const char *call, const IOReturn result, const std::vector<unsigned char> &page) {
  if (observer != nullptr) observer(call, result, page);
  return result;
}

void fail(smart_drive &drive, const std::string &what, const IOReturn result) {
  drive.state = darwin_source::state_of_failure(result);
  drive.error = describe(what, result);
}

// What the plug-ins fill. Both kinds of page are 512 bytes; the room after
// them is for a plug-in that would write a larger structure.
constexpr std::size_t page_size = 512;
std::vector<unsigned char> page_buffer() { return std::vector<unsigned char>(8 * page_size, 0); }

void read_nvme(smart_drive &drive, const io_service_t service) {
  drive.protocol = "nvme";
  drive.media = "ssd";
  smart_plugin<IONVMeSMARTInterface> smart;
  IOReturn result = smart.open(service, kIONVMeSMARTUserClientTypeID, kIONVMeSMARTInterfaceID);
  if (result != kIOReturnSuccess) return fail(drive, "opening the NVMe SMART plug-in", result);
  std::vector<unsigned char> log = page_buffer();
  result = seen("NVMe SMARTReadData", (*smart.table)->SMARTReadData(smart.table, reinterpret_cast<NVMeSMARTData *>(log.data())), log);
  if (result != kIOReturnSuccess) return fail(drive, "reading the NVMe health log", result);
  log.resize(page_size);
  if (detail::is_blank(log)) {
    drive.state = smart_state::error;
    drive.error = "the NVMe health log came back empty";
    return;
  }
  drive.source = "iokit";
  drive.state = smart_state::available;
  apply_nvme_health_log(drive, log);
}

void read_ata(smart_drive &drive, const io_service_t service) {
  drive.protocol = "ata";
  smart_plugin<IOATASMARTInterface> smart;
  IOReturn result = smart.open(service, kIOATASMARTUserClientTypeID, kIOATASMARTInterfaceID);
  if (result != kIOReturnSuccess) return fail(drive, "opening the ATA SMART plug-in", result);

  std::vector<unsigned char> identify = page_buffer();
  UInt32 length = 0;
  result = seen("GetATAIdentifyData", (*smart.table)->GetATAIdentifyData(smart.table, identify.data(), page_size, &length), identify);
  if (result != kIOReturnSuccess) return fail(drive, "ATA IDENTIFY", result);
  identify.resize(page_size);
  // A sector that was not filled has the "SMART supported" bit clear, and
  // would make a drive nobody read one that has no SMART - which the default
  // filter hides.
  if (length < page_size || detail::is_blank(identify)) {
    drive.state = smart_state::error;
    drive.error = "ATA IDENTIFY came back empty";
    return;
  }
  if (!apply_ata_identify(drive, identify)) return;

  std::vector<unsigned char> values = page_buffer();
  result = seen("SMARTReadData", (*smart.table)->SMARTReadData(smart.table, reinterpret_cast<ATASMARTData *>(values.data())), values);
  if (result != kIOReturnSuccess) return fail(drive, "SMART READ DATA", result);
  values.resize(page_size);
  if (detail::is_blank(values)) {
    drive.state = smart_state::error;
    drive.error = "the SMART data came back empty";
    return;
  }

  std::vector<unsigned char> thresholds = page_buffer();
  result = seen("SMARTReadDataThresholds", (*smart.table)->SMARTReadDataThresholds(smart.table, reinterpret_cast<ATASMARTDataThresholds *>(thresholds.data())),
                thresholds);
  if (result != kIOReturnSuccess) thresholds.clear();

  Boolean exceeded = false;
  const IOReturn status = (*smart.table)->SMARTReturnStatus(smart.table, &exceeded);
  seen("SMARTReturnStatus", status, std::vector<unsigned char>(1, exceeded ? 1 : 0));
  const bool have_status = status == kIOReturnSuccess;
  const bool failed = exceeded != 0;

  drive.source = "iokit";
  drive.state = smart_state::available;
  apply_ata_attributes(drive, parse_ata_attributes(values, thresholds), have_status ? &failed : nullptr);

  if (drive.media == "ssd") {
    // Log 04h (Device Statistics), pages 00h-07h.
    std::vector<unsigned char> statistics = page_buffer();
    result = seen("SMARTReadLogAtAddress 04h",
                  (*smart.table)->SMARTReadLogAtAddress(smart.table, 0x04, statistics.data(), static_cast<UInt32>(statistics.size())), statistics);
    if (result == kIOReturnSuccess) drive.wear = endurance_used_from_device_statistics(statistics);
  }
}

// disk10 sorts before disk2 as text; compare the numbers.
bool by_disk_number(const std::string &a, const std::string &b) {
  const std::size_t prefix = std::string("disk").size();
  if (a.size() <= prefix || b.size() <= prefix) return a < b;
  const int left = std::atoi(a.c_str() + prefix);
  const int right = std::atoi(b.c_str() + prefix);
  return left != right ? left < right : a < b;
}

// A whole disk and the driver that serves it.
struct disk_entry {
  std::string disk;
  std::shared_ptr<io_ref> driver;
};

}  // namespace

namespace darwin_source {

std::string protocol_of_interconnect(const std::string &interconnect) {
  if (interconnect == kIOPropertyPhysicalInterconnectTypeVirtual) return "virtual";
  if (interconnect == kIOPropertyPhysicalInterconnectTypeSerialATA || interconnect == kIOPropertyPhysicalInterconnectTypeATA) return "ata";
  if (interconnect == kIOPropertyPhysicalInterconnectTypeSerialAttachedSCSI || interconnect == kIOPropertyPhysicalInterconnectTypeSCSIParallel) return "scsi";
  return "unknown";
}

void set_page_observer(const page_observer next) { observer = next; }

smart_state state_of_failure(const IOReturn result) {
  return result == kIOReturnNotPrivileged || result == kIOReturnNotPermitted ? smart_state::denied : smart_state::error;
}

}  // namespace darwin_source

std::vector<smart_drive> read_drives() {
  io_ref drivers;
  // The matching dictionary is consumed by the call.
  const IOReturn listed = IOServiceGetMatchingServices(MACH_PORT_NULL, IOServiceMatching(kIOBlockStorageDriverClass), &drivers.object);
  // Nobody looked at the disks, which is not the same as there being none.
  if (listed != kIOReturnSuccess) throw std::runtime_error(describe("listing the disks in the IOKit registry", listed));

  // The registry hands the drivers out in no particular order. They are put
  // in the order of their disks first, so that which of two namespaces of one
  // controller is listed does not change from one run to the next.
  std::vector<disk_entry> disks;
  for (io_object_t next = IOIteratorNext(drivers.object); next != IO_OBJECT_NULL; next = IOIteratorNext(drivers.object)) {
    const std::shared_ptr<io_ref> held = std::make_shared<io_ref>(next);
    const std::string disk = disk_on_driver(next);
    if (!disk.empty()) disks.push_back({disk, held});
  }
  std::sort(disks.begin(), disks.end(), [](const disk_entry &a, const disk_entry &b) { return by_disk_number(a.disk, b.disk); });

  std::vector<smart_drive> drives;
  std::set<std::uint64_t> seen;
  for (const disk_entry &listed_disk : disks) {
    const std::string &disk = listed_disk.disk;
    const io_ref &driver = *listed_disk.driver;
    smart_drive drive;
    drive.drive = "/dev/" + disk;
    const CFStringRef device = CFSTR(kIOPropertyDeviceCharacteristicsKey);
    drive.model = characteristic(driver.object, device, CFSTR(kIOPropertyProductNameKey));
    drive.serial = characteristic(driver.object, device, CFSTR(kIOPropertyProductSerialNumberKey));
    drive.firmware = characteristic(driver.object, device, CFSTR(kIOPropertyProductRevisionLevelKey));
    const std::string interconnect = characteristic(driver.object, CFSTR(kIOPropertyProtocolCharacteristicsKey), CFSTR(kIOPropertyPhysicalInterconnectTypeKey));
    drive.protocol = darwin_source::protocol_of_interconnect(interconnect);

    io_ref entry;
    const capability found = find_smart(driver.object, entry);
    if (drive.protocol == "virtual" || detail::is_virtual_disk_model(drive.model + " " + device_class(driver.object))) {
      drive.protocol = "virtual";
      drive.state = smart_state::unsupported;
      drive.error = "virtual disk";
    } else if (found == capability::none) {
      drive.state = smart_state::unsupported;
      drive.error = "its driver offers no SMART" + (interconnect.empty() ? std::string() : ", attached by " + interconnect);
    } else {
      if (found == capability::nvme) {
        // One controller may have several namespaces, each a disk, and one
        // health log: it is reported once, on the lowest numbered of them. An
        // ATA drive has its own pages, so two of them are never one.
        std::uint64_t id = 0;
        if (IORegistryEntryGetRegistryEntryID(entry.object, &id) == KERN_SUCCESS && !seen.insert(id).second) continue;
        read_nvme(drive, entry.object);
      } else {
        read_ata(drive, entry.object);
      }
    }
    drives.push_back(drive);
  }
  return drives;
}

}  // namespace smart_check
