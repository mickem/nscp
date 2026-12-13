---
icon: "🔧"
modules: [CheckDisk]
action: conditional
---
**Legacy `CheckDriveSize` prints one colon after the drive.** `Drive=c` used to
render as `c:: Total: ...` (#687); it now renders `c: Total: ...`. With
`CheckAll` the drive is the root path, so the line reads `C:\ Total: ...`
instead of `C:\: Total: ...`.

Only a script that parses the text of the legacy command needs to change. The
modern `check_drivesize` is unaffected.
