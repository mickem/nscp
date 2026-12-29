Checks the SMART health of every physical drive: the drive's own pass/fail
verdict plus the attributes that give early warning of disk loss — reallocated,
pending and uncorrectable sectors, NVMe media errors and spare capacity, SSD
wear and temperature. One row is reported per drive.

The data is read natively, with no `smartctl` or vendor tool installed:

| Platform | Drive type | How it is read |
|----------|------------|----------------|
| Windows  | SATA/ATA   | `SMART_RCV_DRIVE_DATA` / `SMART_SEND_DRIVE_COMMAND` on `\\.\PhysicalDriveN` (`source=ioctl`) |
| Windows  | NVMe       | `IOCTL_STORAGE_QUERY_PROPERTY` for the SMART / Health Information log page (Windows 10 / Server 2016 and later) |
| Windows  | Anything the IOCTLs cannot reach | `MSStorageDriver_FailurePredictStatus` / `...Data` / `...Thresholds` in `root\WMI` (`source=wmi`) |
| Linux    | SATA/ATA on a libata port | `SG_IO` with an ATA PASS-THROUGH(16) command (`source=sg_io`) |
| Linux    | NVMe       | `NVME_IOCTL_ADMIN_CMD`, Get Log Page 02h (`source=nvme_ioctl`) |
| macOS    | NVMe       | The SMART / Health Information log page, through the IOKit plug-in of a driver that publishes `NVMe SMART Capable` (`source=iokit`) |
| macOS    | SATA/ATA   | IDENTIFY and the SMART commands, through the IOKit plug-in of a driver that publishes `SMART Capable` (`source=iokit`) |

The macOS reader is new. Its NVMe half has been compared with `smartctl` on
the internal SSD of one Apple silicon Mac, where every value matched, run as
an administrator's account without root; whether the agent's own service
account may read the drive has not been established. Its SATA half has read
one drive, the Apple SSD of an Intel MacBook Air: the table it returned was
checked byte for byte, and model, serial, firmware and health matched macOS.
No hard disk and no third-party SATA drive has been read, so compare such a
drive's first answers with `smartctl -a` before relying on them. A
Mac's drives are its whole disks (`/dev/disk0`); a mounted disk image is
one of them, with `smart_state=unsupported`.

#### Privileges

Reading SMART needs an elevated agent: the Windows service (LocalSystem) has
that by default. On Linux the ATA path needs `CAP_SYS_RAWIO` and the NVMe path
`CAP_SYS_ADMIN`, which in practice means running the agent as root.
On macOS the agent asks the drive's own driver, which decides who may; whether
the service account (`_nsclient`) is allowed has not been established. If it is
refused, the drive is `denied` and the check `UNKNOWN`, as described next.

#### Drives that cannot be read

A drive the filter keeps but whose SMART could not be read - `smart_state=denied`
(the agent is not elevated) or `error` (the read failed) - has not been checked,
so the check gives no verdict on it: the whole result is **UNKNOWN**, naming each
such drive and why, and carries **no performance data** (its counters would only
be placeholders). This holds next to drives that were read, too: the unread one
may be the failing one. A `filter` that excludes the drive takes it out of the
result like any other.

#### Drives without SMART

Virtual disks (virtio, Hyper-V, Storage Spaces), hardware RAID volumes and SAS
disks have no ATA or NVMe SMART to read; they get `smart_state=unsupported`. A
hypervisor's emulated disk is recognised by its model (`Msft Virtual Disk`,
`Virtual HD`, `VMware`, `QEMU`, `VBOX`, Xen, virtio) as well as by its bus, since
a Hyper-V Gen1 or VMware disk sits on an emulated ATA or SCSI bus. On Windows a
disk on any bus other than ATA/SATA or NVMe (USB, SD, SAS, iSCSI, RAID) is still
asked, since some drivers pass SMART through, but a failure there - including
failing to open the disk - is `unsupported` rather than `error` or `denied`;
only an ATA/SATA or NVMe drive that cannot be opened or read makes the check
UNKNOWN. The
default filter (`smart_state != 'unsupported'`) drops them, so a virtual machine
lands in the empty state — `UNKNOWN: No drives with SMART data found`. Add
`empty-state=ok` when the check is deployed to physical and virtual hosts alike.
SAS/SCSI log pages are not read. On macOS a disk is `unsupported` when its
driver does not offer SMART, which includes most USB enclosures, and nothing is
sent to it.

#### Values that are not reported

A drive only reports the attributes its vendor implements. Error counters it does
not keep (an NVMe drive has no "reallocated sectors") read `0`; measurements it
does not report (`temperature`, `wear`, `power_on_hours`, `power_cycles`,
`available_spare`, `data_written`, `data_read`) read `-1`. So `temperature > 55`
never fires on a drive without a temperature sensor.

`wear` is the share of the rated write endurance used, and may pass 100 on a
drive that has outlived its rating: the NVMe *percentage used*, or for an ATA SSD
the *Percentage Used Endurance Indicator* from the standard Device Statistics
log (log 04h, Solid State page 07h, read with SMART READ LOG). It is not taken
from the vendor "life remaining" attributes (177, 231, 233, 202, 169): those
mean different things per vendor and model - 233 is NAND gigabytes written on
some WD/SanDisk SSDs - and only a per-model database can tell them apart. So an
ATA SSD without the Device Statistics log, a drive that does not report itself
as solid-state (`media` is `ssd`, from the rotation rate in its IDENTIFY data),
and a drive read through the Windows WMI fallback report no wear (`-1`).

On Linux, ATA commands are only sent to disks on a libata port (a sysfs vendor
of `ATA`). USB sticks, card readers, USB-to-SATA bridges and SAS disks are
`unsupported` without being opened: some USB bridges hang or reset on an ATA
PASS-THROUGH. ATA counters are taken from the low 32 bits of the raw
value, which is where every vendor keeps the count.

#### Thresholds

| Option     | Default |
|------------|---------|
| `filter`   | `smart_state != 'unsupported'` |
| `warning`  | `failing_attributes > 0 or reallocated_sectors > 0 or pending_sectors > 0 or uncorrectable > 0 or reported_uncorrectable > 0 or media_errors > 0 or wear > 80` |
| `critical` | `predict_failure = 1` |

`predict_failure` is the drive's own verdict: an ATA *SMART RETURN STATUS* that
reports a threshold exceeded (or, when the status cannot be read, a pre-failure
attribute at or below its threshold), any NVMe critical warning bit, or WMI's
`PredictFailure`. `failing_attributes` counts every attribute at or below its
vendor threshold, including old-age ones (such as a too-hot airflow
temperature) that do not by themselves fail the drive.

One family is excepted. The SSDs Apple fitted to its Intel Macs (model `APPLE
SSD ...`) publish a threshold of 100 on attributes they do not flag, with a
value at or under it, so a healthy one would count several failing attributes
and not the same ones twice. Those attributes are listed with the threshold
the drive gave and are not counted; the two the drive does flag are. On these
drives attributes 174 and 175 are megabytes read and written, and are named
so.

`-w` and `-c` bound the temperature, the one value here with no vendor
threshold behind it: `check_smart -w 50 -c 60` warns above 50°C and goes
critical above 60°C, on top of the default conditions. Interface CRC errors
(`crc_errors`) are not in the defaults: they almost always point at a cable or
backplane and the counter never resets, so add them explicitly if wanted.

The `serial` keyword is available for templates and filters but is not part of
the default output.
