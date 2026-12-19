---
icon: "📦"
modules: [packaging]
action: conditional
---
**Building from source now needs SQLite (3.24 or newer).** Nothing to do when
installing a released package. If you build NSClient++ yourself, install the
development package first (`libsqlite3-dev` on Debian/Ubuntu, `sqlite-devel` on
RHEL and its relatives; macOS has it in the SDK) or, on Windows, download the
SQLite amalgamation and point `SQLITE_SOURCE_DIR` at it — the configure step
stops without it. To build without SQLite, pass `-DNSCP_WITH_SQLITE=OFF`: the
agent then keeps its state in a file as before. The legacy Windows XP build
is built that way: SQLite 3.54 and later call functions Windows XP does not
have. Nothing uses the library
yet; it is there for the agent's stored state (log and event log bookmarks,
disk trends, web sessions), which is moving to a database. See
[build.md](https://github.com/mickem/nscp/blob/main/build.md).
