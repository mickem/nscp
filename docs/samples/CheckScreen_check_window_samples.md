**All visible windows with the default thresholds (a dialog warns, a hung window is critical):**

```
check_window
OK: 2 window(s) ok
```

**The kiosk browser must be in the foreground, showing the dashboard:**

```
check_window "filter=is_foreground = 1" "warning=none" "critical=title not like 'Sales Dashboard'"
OK: 1 window(s) ok
```

**Show what is in the foreground:**

```
check_window "filter=is_foreground = 1" "ok-syntax=%(status): %(list)" "detail-syntax=${process}: ${title} (fullscreen ${is_fullscreen})"
OK: msedge.exe: Sales Dashboard - Microsoft Edge (fullscreen 1)
```

**A dialog has popped up over the kiosk:**

```
check_window
WARNING: MusNotification.exe: Windows Update
```

**Any dialog at all is critical:**

```
check_window "filter=is_dialog = 1" "warning=none" "critical=count > 0"
CRITICAL: MusNotification.exe: Windows Update|'count'=1;;0
```

**The kiosk application stopped responding:**

```
check_window
CRITICAL: msedge.exe: Sales Dashboard - Microsoft Edge, MusNotification.exe: Windows Update
```
