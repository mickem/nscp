# Built on every platform. The checks, filters and collector are
# platform-neutral; the data sources are picked in CMakeLists.txt: `_win`,
# or the shared `_unix` files over a `_linux` (mntent, /proc/diskstats, sysfs)
# or `_darwin` (getfsstat, IOKit) reader. The macOS build has no SMART reader
# yet, and check_smart says so there.
set(BUILD_MODULE 1)
