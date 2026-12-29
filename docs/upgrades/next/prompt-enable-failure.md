---
icon: "🔧"
modules: [CommandClient]
action: none
---
**`enable` and `disable` in `nscp test` say when the change was not saved.** They
answered *enabled successfully* even when the settings file could not be
written. They now show the reason instead.
