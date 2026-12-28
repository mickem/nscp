# Built on every platform. Only what the real-time thread waits on differs, and
# is picked in CMakeLists.txt: folder notifications on Windows, inotify
# (`_linux`) or kqueue (`_darwin`) elsewhere.
set(BUILD_MODULE 1)
