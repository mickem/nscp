---
icon: "🧪 🔒"
modules: [CheckScreen]
action: none
---
**New experimental `CheckScreen` module checks what a kiosk or wall screen is
showing.** Nothing to do: the module is Windows only, experimental and not
loaded by default, and its installer feature, `ScreenPlugin`, is not
installed by default either - select it, or add it to `ADDLOCAL`. An
`ADDLOCAL=ALL` install does include it; `REMOVE=ScreenPlugin` leaves it out. `check_screen` compares configured regions of the
console's screen with references learned on the device (`similarity`,
`brightness`, `uniformity`, `dominant_color`, `unchanged_for`), and
`check_window` reports the windows on it (foreground title and process,
dialogs, hung windows). Regions live under `/settings/screen/regions`, and
`nscp screen --learn`, `--show` and `--snapshot` learn and inspect them on the
device. The capture runs in a new helper, `nscp-screen-helper.exe`, which the
agent starts inside the logged-in console session; that needs the service to
run as LocalSystem, the default. When nobody is logged in at the console the
checks return UNKNOWN (`no-session=critical` raises it). See
[Monitoring a kiosk or wall screen](../scenarios/kiosk-screen.md) and the
[security notice](../security/notices.md#checkscreen-what-the-agent-reads-from-the-console-screen).
