---
icon: "🔧"
modules: [CheckTaskSched]
action: conditional
---
**`MinCrit` in the deprecated `CheckTaskSched` command is now a minimum.** It
was compared the wrong way round: `MinCrit=5` was critical with more than five
matching tasks and OK with fewer. It is now critical with fewer than five, as
`MinWarn` already was a warning. If you use `MinCrit`, check that the value is
the lowest number of tasks you accept; to be alerted on too many, use
`MaxCrit`. `check_tasksched` is not affected.
