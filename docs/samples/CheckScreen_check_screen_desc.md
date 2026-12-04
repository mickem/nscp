#### About `check_screen`

`check_screen` answers one question about a kiosk or wall screen: is it
showing what it should? It returns one row per configured screen region,
measured from a capture of the physical console's screen.

Each region is reduced to a *signature*: the region downscaled by area
averaging to a 32×32 grid of colours. Every keyword is computed from that
grid, never from full-resolution pixels, which is what makes the comparison
tolerant of anti-aliasing and small rendering shifts, and what keeps a stored
reference from being readable screen content.

| Keyword | What it is good for |
|---------|---------------------|
| `similarity` | The share of the region that still looks like its learned reference (0–100). A cell within a few levels of the reference counts as a match, one far from it as a mismatch. A wrong page lands well below 70; the same page with refreshed figures stays in the high 90s. It tells a wrong page from the right one, not one paragraph from another. |
| `brightness` | Mean luminance (0–100). Near 0 is a black screen. |
| `uniformity` | How close the region is to one flat colour (0–100). High on blank pages and many error screens. |
| `dominant_color` | The most common colour bucket: `black`, `white`, `grey`, `red`, `orange`, `yellow`, `green`, `cyan`, `blue`, `purple`, `magenta`. |
| `unchanged_for` | Seconds since the region last changed, measured between captures. |
| `has_reference` | Whether a reference has been learned for the region with its current monitor and area. |

The defaults warn on a region that has no reference yet, and go critical on
a black region (`brightness < 3`) or a region that no longer matches its
reference (`similarity < 70`).

##### Regions and references

Regions are configured on the device, one section each:

```ini
[/settings/screen/regions/content]
monitor = 0
area = 0%,12%,100%,88%
mask = 90%,0%,10%,6%
```

`area` is x,y,width,height in percent of the monitor, so a resolution change
does not move the region. `mask` (percent of the region, several separated by
`;`) leaves out parts that legitimately change, such as a clock or a ticker;
masked parts count for no keyword, `unchanged_for` included.

References are learned locally, by an administrator on the device, while the
screen shows the correct content:

```
nscp screen --learn content     # or --learn-all
nscp screen --show              # live values for every region, monitors and windows
nscp screen --snapshot C:\temp\screen.bmp --region content
```

`--snapshot` is the only thing that ever writes an image. Moving a region's
area or monitor makes its reference stale (`has_reference` false) until it is
learned again.

##### `unchanged_for`

The first version has no background sampler: each check captures the screen,
and `unchanged_for` is the time since a check last saw the region change. Its
resolution is therefore the check interval, and it reads 0 on the first check
after the agent starts. Run the check more often than the freeze you want to
catch.

##### When there is nothing to look at

The agent runs as a service in session 0, which has no desktop, so the
capture runs in a small helper (`nscp-screen-helper.exe`) the agent starts
inside the logged-in console session. That needs the service to run as
LocalSystem, the default. When nobody is logged in at the console, or the
console is locked, the check returns UNKNOWN with a message starting
`No interactive console session`; `no-session=critical` raises that on a
kiosk, where nobody being logged in is itself the fault. Remote Desktop
sessions are not looked at.

A capture reads what Windows composes, not the glass: a dark panel, a pulled
cable or a wrong input are not detected, and hardware-overlay or protected
video can capture as black.
