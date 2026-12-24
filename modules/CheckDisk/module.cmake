# Built on every platform. The checks, filters and collector are
# platform-neutral; the data sources are picked in CMakeLists.txt: `_win`,
# or the shared `_unix` files over a `_linux` (mntent, /proc/diskstats, sysfs)
# or `_darwin` (getfsstat) reader. The macOS build has no disk statistics or
# SMART reader yet, and check_disk_io and check_smart say so there.
set(BUILD_MODULE 1)
