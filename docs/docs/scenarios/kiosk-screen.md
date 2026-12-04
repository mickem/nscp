# Monitoring a Kiosk or Wall Screen

**Goal:** Know when a kiosk, a digital sign or a wall-mounted dashboard stops
showing what it should: a browser error page instead of the dashboard, a
black or frozen screen, a dialog on top of the application, or nobody logged
in at all.

<!-- @formatter:off -->
!!! warning "Experimental"
    `CheckScreen` is experimental: its keywords, defaults and output may still
    change. It runs on Windows only.
<!-- @formatter:on -->

The target is a dedicated display device: logged in automatically, never
locked, showing one application in a fixed layout. The checks only observe:
nothing is clicked or typed, and no screenshot leaves the device.

---

## Prerequisites

The module is not installed by default. On Windows, select **Screen
validation** in the installer's feature tree, or name the feature on a silent
install (`ADDLOCAL=ALL` includes it too):

```
msiexec /i NSCP-<version>-x64.msi ADDLOCAL=CheckPlugins,NRPEPlugins,ScreenPlugin
```

Then enable it:

```ini
[/modules]
CheckScreen = enabled
NRPEServer  = enabled   ; or whichever transport your monitoring server uses
```

The agent must run as **LocalSystem** (the default service account): the
screen is read by a small helper, `nscp-screen-helper.exe`, which the agent
starts inside the logged-in console session, and only LocalSystem may start a
process there. Remote Desktop sessions are not looked at.

---

## Step 1: the exact signals first (`check_window`)

The cheapest and most reliable signals need no pixels: which application is
in the foreground, and whether anything sits on top of it.

```
check_window "filter=is_foreground = 1" "warning=none" "critical=title not like 'Sales Dashboard' or is_fullscreen = 0"
OK: 1 window(s) ok
```

```
check_window "filter=is_dialog = 1" "warning=none" "critical=count > 0"
CRITICAL: MusNotification.exe: Windows Update|'count'=1;;0
```

`check_window` with no arguments warns on any dialog and goes critical on a
window Windows reports as not responding.

---

## Step 2: describe what the screen should show (`check_screen`)

Configure the parts of the screen to watch. Coordinates are percentages of
the monitor (`x,y,width,height`), so a resolution change does not move them.

```ini
[/settings/screen/regions/content]
monitor = 0
area = 0%,12%,100%,88%
; a clock in the top-right corner of the region changes every minute
mask = 90%,0%,10%,6%

[/settings/screen/regions/header]
area = 0%,0%,100%,12%
```

Not sure where the parts of the screen are? Take a screenshot on the device
(this is the only command that ever writes an image, and it only writes it
locally):

```
nscp screen --snapshot C:\temp\screen.bmp
```

Then, **on the device, while the screen shows the correct content**, learn
the references:

```
nscp screen --learn-all
Learned content (1920x951 px)
Learned header (1920x130 px)
```

`nscp screen --show` prints the live values of every region, the monitors and
the windows, which is what to choose thresholds from.

---

## Step 3: the check

```
check_screen
OK: content: similarity 98%, brightness 54%, blue, header: similarity 100%, brightness 23%, blue|'content_brightness'=54%;;3 'content_similarity'=98%;;70 'header_brightness'=23%;;3 'header_similarity'=100%;;70
```

The defaults go critical on a black region (`brightness < 3`) and on a region
that no longer looks like its reference (`similarity < 70`), and warn on a
region with no reference yet. A browser error page in place of the dashboard:

```
CRITICAL: content: similarity 12%, brightness 97%, white|'content_brightness'=97%;;3 'content_similarity'=12%;;70
```

### A frozen screen

`unchanged_for` is the number of seconds since a check last saw the region
change. A live dashboard that stops updating:

```
check_screen region=content "warning=none" "critical=unchanged_for > 300"
CRITICAL: content: similarity 98%, brightness 54%, blue|'content_unchanged_for'=400s;;300
```

It is measured between checks, so schedule the check more often than the
freeze you want to catch, and mask anything (a clock, a ticker) that keeps
changing on a frozen screen.

### Nobody logged in

When nobody is logged in at the console, or the console is locked, both
checks return UNKNOWN:

```
No interactive console session: nobody is logged in at the console
```

On a kiosk that is itself the fault; raise it with `no-session=critical`.

---

## Customisation

| To catch | Use |
|----------|-----|
| The blue Windows error screen | `"critical=similarity < 70 or dominant_color = 'blue'"` |
| A blank page (any colour) | `"warning=uniformity > 95"` |
| Only one region | `region=content` (repeatable) |
| A different application in front | `check_window "filter=is_foreground = 1" "critical=process != 'msedge.exe'"` |

---

## Limits

- A capture reads what Windows composes, not the glass: a dark panel, a
  pulled cable or a wrong input are not detected.
- Hardware-overlay or protected video can capture as black.
- `similarity` tells a wrong page from the right one, not one paragraph from
  another: two pages of the same template score high.
- `check_window` exposes window titles to anyone allowed to run checks.

---

## Next steps

- [CheckScreen reference](../reference/check/CheckScreen.md) for every keyword and option.
- [Active monitoring with NRPE](nrpe.md) to schedule the checks from your monitoring server.
