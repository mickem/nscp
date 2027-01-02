# Upgrade notes

This directory is the source of the [Upgrading](../docs/setup/upgrading.md)
page. Every note is its own file, so branches that each add a note never edit
the same file and never conflict; the page is assembled when the documentation
is built (`docs/hooks/notes.py`, run as an mkdocs hook). Security notices work
the same way, see [`docs/security/`](../security/README.md).

## Adding a note

Create `docs/upgrades/<version>/<slug>.md`, where `<slug>` is a short
kebab-case name for the change and `<version>` is **`next`** — the bucket for
everything that has not shipped yet, which the page shows as *Unreleased* and
sorts above every release. Use a real version number only when adding a note to
a release that is already out.

Notes stay under `next/` until the release is cut, at which point the directory
is renamed to the version (`git mv docs/upgrades/next docs/upgrades/0.19.0`) in
the release commit. Naming the release up front means guessing it, and moving
every note again when the guess is wrong.

That rename is also what builds the release. A push to `main` that adds a
`docs/upgrades/<version>/` directory which did not exist before and is not
tagged yet starts `.github/workflows/build-release.yml`: the signed Windows
build, every other platform, and a draft GitHub release named after the
directory, pinned to the merged commit. So:

* only the release pull request adds a version directory, and exactly one;
* a note added later to a release that is already out goes into its existing
  directory, which does not start a build;
* the directory name is the version that ships. The build warns when it differs
  from the one the commit subjects imply, but builds the name you chose.

A release whose build failed for reasons unrelated to the code is re-cut by
running *Build release* by hand from the Actions tab with the version.

```markdown
---
icon: "🔒"
modules: [NRPEServer]
action: none
---
**NRPE hardening: a new `expose version` setting.** Nothing to do on a default
install. `NRPEServer` gained `expose version` (default `true`); set it to
`false` to answer the unauthenticated `_NRPE_CHECK` ping with a generic
message. See the
[security notice](../security/notices.md#nrpe-decoded-argument-metachar-guard-optional-version-banner-and-consistency-fixes).
```

The front matter:

| Key        | Required | Meaning |
|------------|----------|---------|
| `modules`  | yes      | The modules the change concerns: module directory names (`NRPEServer`, `CheckSystem`, …) or one of the areas below. The reader filters the page on these, so name every module a reader must have enabled to be affected — and nothing else. |
| `action`   | yes      | What the reader has to do: `required` (everyone running the tagged modules must change something), `conditional` (only setups that use the feature the note describes have to check, e.g. "if you set `insecure = true`…"), or `none` (nothing to do, the note is informational). Rendered as a badge and behind the *may need action only* switch of the page filter. |
| `icon`     | no       | Emoji shown in front of the title (🔒 security, 💥 breaking, 🔧 settings/CLI, 📊 perfdata, ⏱️ timing, 📤 submission, …). Several may be combined (`"📨 🔒"`). |
| `security` | no       | `true`/`false`; defaults to whether `icon` contains 🔒. Marks the note for the *security-relevant only* switch. |

Areas, for changes that are not tied to one module (in the page filter
`core`, `filters` and `packaging` appear as one *service* check, since every
installation runs them; `docs` stays its own check):

| Area        | Use for |
|-------------|---------|
| `core`      | the service itself, the settings engine, the `nscp` command line, permissions, includes/paths |
| `filters`   | the shared filter/check framework (keywords, thresholds, syntax templates, perf-config) — affects every check |
| `packaging` | installers, packages, bundled dependencies, licensing |
| `docs`      | the documentation build |

The body is ordinary Markdown. It renders as one bullet on the page, so:

* The first line must start with a bold **title** (ending in a period), the
  same style as the GitHub release notes.
* Nested lists, tables and fenced code blocks are fine; write them at column 0.
* Links are resolved from `docs/docs/setup/`, so link to other pages as the
  Upgrading page does: `../security/notices.md#…`, `../concepts/permissions.md`.
* Do not add headings — the version heading is generated.

Notes within a version are ordered by file name. The migrated history carries
a `NNN-` prefix to keep its original order; new files sort after it
alphabetically, or take a prefix of their own when the order matters (security
notes first, say).

Check your note without building the site:

```
python3 docs/hooks/notes.py --check
```

It rejects a missing front matter, an unknown module name, a missing or
unknown `action`, a directory that is neither `next` nor a version number, and
a body without a bold title. `--render docs/docs` writes the assembled pages over the stubs, for
a documentation build that does not run mkdocs from this repository.

## The feed

The build also publishes the notes as data, `upgrades.json` at the root of the
site (`https://nsclient.org/upgrades.json`; `python3 docs/hooks/notes.py --json
FILE` writes it without building the site). It is not a second list to keep in
step with the page: the same hook writes both from the same note files in the
same build. The published one is built by the site repository
(`www.nsclient.org`), which carries a copy of the hook and of the notes of the
releases that are out - so it has no `next`. The agent's web UI reads it to
show an operator what an upgrade would change for them - *Upgrade notes* in
the menu, and a card on the dashboard - and a command line client is meant to
read the same file. So its shape is a contract:

```json
{
  "schema": 1,
  "page": "https://nsclient.org/docs/setup/upgrading/",
  "areas": {"service": ["core", "filters", "packaging"], "docs": ["docs"]},
  "names": {"CheckSystemUnix": "CheckSystem"},
  "versions": [
    {"version": "next", "released": false, "notes": [
      {"id": "check-ping-unprivileged", "title": "…", "icon": "🔧",
       "modules": ["CheckNet"], "action": "none", "security": false,
       "body": "**…** Markdown, links absolute."}
    ]},
    {"version": "0.30.2", "released": true, "notes": []}
  ]
}
```

`versions` is newest first, `next` (`released: false`) above every release;
`id` is the note's file name and is unique within its version; `title` is the
bold lead-in as plain text; `body` is the note as written, with its links
pointed at the site. A reader picks the notes for an upgrade *from* one
version *to* another like this, and every reader has to agree on it:

1. keep the versions newer than *from*, up to and including *to* (compare the
   numbers part by part; `next` is newer than any of them);
2. of their notes, keep those tagged with a module the agent has enabled, or
   with one of the `areas.service` tags - the agent itself, which every
   installation runs. A note tagged only `docs` concerns no agent.

A tag is the module's directory, which is not always the name the agent
reports: `CheckSystemUnix` builds as `CheckSystem`. `names` maps such a tag to
the reported name (`MODULE_NAMES` in `notes.py`; the test holds it to the
`module.json` files), and a reader compares `names[tag]`, or the tag itself
where it has no entry, with the agent's module list. Two tags can then share a
name, and an agent does not say which of the two it is: one running
`CheckSystem` is shown the notes tagged `CheckSystem` and those tagged
`CheckSystemUnix`. A reader that does not know which modules the agent runs -
the list is loading, or the caller may not read it - must not treat that as
"none": it waits, or shows every module's notes and says so.

`action` (`required`, `conditional`, `none`) and `security` are there to
narrow the result further. The web UI's copy of these rules is
`web/src/upgrades/feed.ts`.

Adding a key is not a change of shape: readers ignore what they do not know.
Anything an existing reader would misread - a key renamed or removed, a new
`action` - is, and needs `FEED_SCHEMA` in `notes.py` raised; a reader refuses a
`schema` newer than the one it was written for rather than guess. The web UI
fetches the file from the browser, so the site has to serve it with
`Access-Control-Allow-Origin`, and the agent's Content-Security-Policy names
the host (`libs/mongoose-cpp/Helpers.cpp`): moving the file means changing
both.

## What goes here

The same content as the release's *Upgrade notes*: breaking changes, behaviour
changes that need operator action, and new or removed defaults. A
security-relevant change also gets an entry on
[Security notices](../docs/security/notices.md), with the note here carrying 🔒
and linking to it. See `CLAUDE.md` at the repository root for the release-note
conventions.
