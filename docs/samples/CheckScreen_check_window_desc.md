#### About `check_window`

`check_window` returns one row per visible top-level window on the console's
screen: its title, the executable that owns it, its window class, and whether
it is in the foreground, a standard dialog (`#32770`), not responding,
always-on-top or covering its whole monitor. These are exact signals that need
no pixels and no learned reference, so they are the place to start on a kiosk:
the right application in the foreground, full screen, and nothing on top of
it.

Tool windows and windows Windows keeps hidden ("cloaked" store apps, windows
on other virtual desktops) are not listed. The defaults warn on a dialog and go
critical on a hung window; an empty result is OK, so
`"filter=is_dialog = 1" "critical=count > 0"` works as written.

Window titles can be sensitive (a document name, a customer's name in a
browser tab): `check_window` exposes them to anyone allowed to run checks on
the agent.

The windows are read by the same capture helper `check_screen` uses, inside
the console session, with the same `no-session` contract: UNKNOWN unless
raised when nobody is logged in. Unlike `check_screen`, a locked console still
lists its windows; none of them is in the foreground then.
