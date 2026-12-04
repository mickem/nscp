The examples assume two regions, `content` and `header`, configured under
`/settings/screen/regions` and learned with `nscp screen --learn-all` while
the screen was correct (see the description below).

**Check every region with the default thresholds:**

```
check_screen
OK: content: similarity 98%, brightness 54%, blue, header: similarity 100%, brightness 23%, blue|'content_brightness'=54%;;3 'content_similarity'=98%;;70 'header_brightness'=23%;;3 'header_similarity'=100%;;70
```

**The kiosk browser shows an error page instead of the dashboard:**

```
check_screen region=content
CRITICAL: content: similarity 12%, brightness 97%, white|'content_brightness'=97%;;3 'content_similarity'=12%;;70
```

**A black screen is critical whether or not the region has a reference:**

```
check_screen region=content
CRITICAL: content: similarity 0%, brightness 0%, black|'content_brightness'=0%;;3 'content_similarity'=0%;;70
```

**Catch the blue Windows error screen by its colour as well as by the reference:**

```
check_screen region=content "critical=similarity < 70 or dominant_color = 'blue'"
CRITICAL: content: similarity 0%, brightness 37%, blue|'content_similarity'=0%;;70
```

**A frozen dashboard: nothing in the region has changed for five minutes:**

```
check_screen region=content "warning=none" "critical=unchanged_for > 300" "detail-syntax=${region}: unchanged for ${unchanged_for}s"
CRITICAL: content: unchanged for 400s|'content_unchanged_for'=400s;;300
```

**Nobody is logged in at the console (the default is UNKNOWN; raise it on a kiosk):**

```
check_screen no-session=critical
No interactive console session: nobody is logged in at the console
```

**The console is locked:**

```
check_screen
No interactive console session: the console is locked or showing a secure desktop (Winlogon)
```
