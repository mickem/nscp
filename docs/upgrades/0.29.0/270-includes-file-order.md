---
icon: "🔧"
modules: [core]
action: conditional
---
**`[/includes]` entries now take effect in the order the file lists them.** Only if two included files set the same key. The first include that sets a key wins, and "first" used to mean the include whose *name* (the part before `=`) sorts first alphabetically, not the one written first (#565). With

```ini
[/includes]
site = site.ini
base = base.ini
```

a key set in both files used to come from `base.ini`; it now comes from `site.ini`. If you relied on the old order, reorder the entries so the file that should win comes first. Includes that set different keys are unaffected.
