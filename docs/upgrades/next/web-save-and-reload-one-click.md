---
icon: "🔧"
modules: [WEBServer]
action: none
---
**Web UI: a module page saves, stores and reloads in one click.** Nothing to
do. The bar at the bottom of a module's settings page used to take two steps:
`Save` wrote the changes to the running agent, and a second `Save and reload`
stored them in the configuration file and reloaded the agent. There is now one
`Save and reload` button that does all three, so a change is in effect when the
button says so, and `Test connection` can be used straight after. Two things
follow from that: every save reloads the agent, where several pages could be
saved and then reloaded once before; and because the configuration file is
written whole, the click also stores any change the agent holds that the file
does not have yet (from the raw settings page or another REST client) - the
bar says when there are any and shows the diff. The list of a page's
unsaved changes now shows what each one replaces (`old → new`), which is
where a change is reviewed before the click. The raw `Settings` page and the
banner at the top of the app are unchanged.
