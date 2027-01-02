---
icon: "👥"
modules: [NCPAServer]
action: none
---
**The NCPA server has `user/countlist`, and `system/processor` as NCPA has it.**

- **`user/countlist`** is the number of users logged on with their names in the
  text, `OK: Countlist was 2 [alice,bob] users`. It takes `-w` and `-c` as
  `user/count` does.
- **`system/processor`** is the CPU's identifier on Windows
  (`Intel64 Family 15 Model 107 Stepping 1, GenuineIntel`) and `arm` or `i386`
  on macOS. It was the architecture on every platform; on Linux it still is,
  now spelled as the kernel spells it (`aarch64`, not `arm64`).
