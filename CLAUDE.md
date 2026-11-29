# Project conventions

## Git commits
- This project requires the [Developer Certificate of Origin](https://developercertificate.org/)
  (DCO): every commit must carry a `Signed-off-by` trailer with **your own** real
  name and email, for example:
  `Signed-off-by: Jane Doe <jane@example.com>`
  The easiest way is to commit with `git commit -s`, which appends the trailer
  from your configured git identity.
- The DCO bot accepts a `Signed-off-by` that matches **either** the commit's
  author **or** its committer, so signing off with your own identity on work you
  author is enough (and a cherry-picked commit that keeps the original author's
  sign-off still passes). If you do not already have a git identity configured
  (globally or for this repo), set one to your own name and email:
  `git config user.name "Jane Doe" && git config user.email "jane@example.com"`
  If you already have one, keep it and just make sure it is the name and email
  you sign off with.
- **AI agents (Claude Code cloud sessions):** the sign-off belongs to the
  *human* running the session, who reviews, tests and certifies the change —
  never to the agent, and never to a hard-coded maintainer. The session commits
  as `Claude <noreply@anthropic.com>` (the committer), so that human must be the
  commit's **author**: each person sets `GIT_AUTHOR_NAME` / `GIT_AUTHOR_EMAIL`
  to their own identity in their own cloud environment's variables. The
  SessionStart hook (`.claude/hooks/session-start.sh`) points `core.hooksPath`
  at `tools/git-hooks/`, whose `commit-msg` hook then appends
  `Signed-off-by: <author>` as the final trailer, drops any `Signed-off-by` or
  `Co-authored-by` carrying an `@anthropic.com` address, and refuses a commit
  whose author is the agent. So in a session: commit with a plain
  `git commit` (not `-s`, which would sign off as the committer, i.e. the
  agent), do not type a `Signed-off-by` yourself, and never bypass the hook
  with `--no-verify`. If the variables are unset the hook refuses the commit:
  ask the user for the name and email they sign off with and pass
  `--author="Name <email>"`, rather than guessing one.
- If an AI coding assistant helped produce a commit, declare it with an
  `Assisted-by:` trailer, using the format codified by the [Linux kernel AI
  coding-assistants policy](https://docs.kernel.org/process/coding-assistants.html):
  `Assisted-by: AGENT_NAME:MODEL_VERSION [tool ...]`, for example
  `Assisted-by: Claude Code:claude-opus-4-8`.
  Do **not** use `Co-authored-by:` for AI assistance: only a human may certify
  the DCO, so an AI must never carry a `Signed-off-by` (which co-authorship
  implies). Keep `Signed-off-by:` as the final trailer — a human always reviews,
  tests, and takes responsibility for the result.
- The **release version is derived from the commit messages**, by
  `codacy/git-version` in `.github/workflows/get-version.yml`. It scans the
  commits since the last tag for `feature:` (bumps the minor version) and
  `breaking:` (bumps the major); everything else is a patch. The match is on
  the message text, not just the subject, so keep those two words out of prose
  unless you mean them. By convention they are a subject prefix. A branch that
  adds user-visible functionality wants at least one `feature:` subject —
  `feature: give \`nscp test\` a real prompt` — or the release it lands in is
  numbered as a patch. Conventional-commit prefixes (`fix:`, `docs:`, `test:`,
  `build:`, `refactor:`) are used for everything else and all read as a patch.
- A **documentation-only** change does not need the full build matrix (Windows
  x64/x86/XP, Debian, RedHat, web, integration tests — roughly 300 machine-
  minutes). GitHub honours `[skip ci]` in the commit message for `push` and
  `pull_request` events; the other accepted spellings are `[ci skip]`,
  `[no ci]`, `[skip actions]`, `[actions skip]`, and a `skip-checks: true`
  trailer. Put it in the **subject**, e.g.
  `docs: document check_battery keywords [skip ci]`.
  A skipped workflow leaves its check `Pending`, not `Passed`. That would
  block the merge if the build checks were **required** by branch protection,
  but they are not: none of the build workflows is a hard-required check on
  `main`, so a pull request whose head commit carries `[skip ci]` is still
  mergeable. It is therefore fine on a docs-only pull request (the *Update
  reference docs* workflow relies on it), on a commit pushed straight to
  `main`, and on a merge commit. Should a build check ever be made required,
  this changes: let CI run on the pull request instead — a docs-only PR is
  one of the cheap ones.
  Reach for it only when the diff genuinely cannot affect a build: `.md` under
  `docs/`, release notes, prose in comments. Anything touching `docs/hooks/`,
  `mkdocs.yml`, the `docs/samples/` wiring or a `CMakeLists.txt` is not
  docs-only.

## C++ conventions

### Optionals: `.value()`, never `*`, `->`, `get()` or `get_ptr()`
Never dereference a `boost::optional` / `std::optional` with `*opt`, `opt->x`,
`opt.get()` or `opt.get_ptr()`. Always read it through `opt.value()` (or
`get_value_or(def)` when you want a default). `boost::optional::get()` is
assert-only, exactly like `*`: it does not throw.

`*opt` on a disengaged optional is **undefined behaviour, not a crash you can
debug**. For an optional holding a `shared_ptr` it resurrects the destroyed
control-block pointer out of the vacated storage, and the copy taken of it
increments a refcount in freed memory; the process then dies somewhere
unrelated with a heap-corruption code (`0xC0000374` on Windows) and no usable
stack. `.value()` throws `boost::bad_optional_access` instead, which the
`catch (const std::exception &)` around every filter evaluation turns into a
reported error on the check rather than a dead agent (#1499).

This holds **even where an `if (opt)` guard sits right above the read**. The
guard is the thing that gets moved, inverted or deleted by a later change, and
using `.value()` everywhere is what stops that edit from silently becoming UB.
Uniformity is the point: a reviewer should never have to trace control flow to
decide whether a given dereference is safe.

### Background threads: `threads::start_guarded_thread`, never a raw `boost::thread`
Never start a background thread with `new boost::thread(...)`,
`std::make_shared<boost::thread>(...)` or `std::thread`. Use
`threads::start_guarded_thread(name, body, reporter)`
(`include/threads/guarded_thread.hpp`), or wrap an existing thread's body in
`threads::run_guarded(...)` where the thread object itself cannot change.
Modules pass `NSC_THREAD_REPORTER`; everything else passes a lambda over the
logger it already holds.

An exception that escapes a thread body calls `std::terminate()` and **the
whole agent dies** - every check on the host stops because one collector hit
one bad sample. The module entry points in `nscapi/nscapi_plugin_wrapper.hpp`
are each wrapped for this reason, but a thread body has no wrapper between it
and the runtime, so the guard has to be there on purpose.

Most bodies did have one, which is why no agent is known to have died this
way - do not claim otherwise in a commit message or a release note. The point
of the rule is that the guard is structural rather than per-site: a couple of
bodies had none, several caught `std::exception` but not everything, and the
code between the inner `try` blocks was covered by neither.

`boost::asio::io_context::run()` is the same hazard one level down: a
completion handler runs arbitrary code (in the socket servers, all the way
into a check) and asio does not catch for it. Run one with
`threads::run_io_context_guarded(name, io, reporter)`
(`include/threads/guarded_io_context.hpp`), which logs what escaped and
re-enters `run()` - asio supports that, and dropping the pool thread instead
leaves the server silently short of workers.

The guard does not restart the body; a worker that dies reports
`Thread '<name>': terminated by an uncaught exception: ...` and stays dead.
**A reporter is handed the finished line and must not reword it** - it picks
the level and the channel, nothing else. The wording is rendered once, in
`threads::detail::render_thread_event()`; reporters used to paste the prefix
in by hand and two of them had drifted off the string the docs tell operators
to alert on. The level is the reporter's: modules log it at critical through
`NSC_THREAD_REPORTER`, the core at error through whatever logger the owning
object holds - so docs tell operators to alert on the wording, not on a
severity. Restart policy is per-worker and belongs in the body - see
`fleet_sync::thread_proc()` for a supervisor loop with a widening backoff.

Re-entering `run()` keeps the *queued* handlers going; it does not bring back
anything the throwing handler owned. A coroutine that throws is destroyed, so
a server whose accept loop lives in one has to respawn it - see
`ServerBeastImpl::spawn_accept_loop()`.

`tools/guarded_threads.py --check` sweeps for raw thread creation and runs in
CI (`.github/workflows/guarded-threads.yml`). A site that genuinely cannot use
the helper goes in its `ALLOWED` set with the reason.

## Check command options
- Boolean check options must be declared as
  `po::value<bool>(&x)->implicit_value(true)->default_value(false)`,
  **not** `po::bool_switch`. Checks are driven over REST, which passes the flag
  as the token `x=true`; `bool_switch` rejects that with "does not take any
  arguments". This only fails over REST, not from the CLI, so it is easy to ship
  broken — cover new boolean options with an integration test.
- Argument passing differs by transport: the CLI passes each `-a key=value` as
  two separate tokens (`--key` then `value`, plus a redundant undashed pair),
  while REST passes a single `key=value` token. Prefer the filter/option helpers
  over hand-rolled argument parsing.

## Adding a new check module
- Modules are auto-discovered: a `modules/<Name>/module.cmake` containing
  `set(BUILD_MODULE 1)` is enough (no top-level CMake edit). Re-run `cmake` on an
  existing build dir to pick up a new module directory.
- `module.json` declares the module and its `commands`. The build **generates**
  the dispatch/export glue (`module.cpp/hpp`) from it: `name` maps to a class
  `<Name>` in `<Name>.h/.cpp`, and every `commands` entry maps to a method of the
  **same name** on that class. Omit the `"metrics"` key unless the class
  implements `fetchMetrics()` — `"metrics":"produce"` generates a call to it and
  will fail to link otherwise.
- **Every module declares its `"category"` in `module.json`** (inside the
  `"module"` object): `check`, `database`, `container`, `server`, `client`,
  `script`, `scheduling` or `tool`. It groups the module in the web UI's
  module list, decides its heading in the reference navigation and the folder
  its reference page lives in (`scripts/python/docs_namespace.py`, which pins
  the folders of modules older than their category); the build refuses an
  unknown value. After adding a module (or changing a category)
  run `python3 scripts/python/docs_nav.py --write` to update
  `docs/mkdocs.yml`; CI runs `--check`.
- **A new module or command is marked experimental in `module.json`.** Add
  `"experimental": true` inside the `"module"` object for a whole module, or on
  a single command entry (converting the `"name": "description"` shorthand to
  `"name": { "description": "...", "experimental": true }`) for one check.
  **A module's flag covers every command it registers**, so mark the module —
  not each entry — when a whole module is new; per-command flags are for a
  settled module that gains a new check. The core resolves the inheritance when
  the registry is read (`registry_query_handler::is_experimental`), so it also
  covers commands a script module registers at runtime. The flag rides the
  registry into `nscp test` (an `(experimental)` suffix in
  `queries`/`aliases`/`list`/`plugins`, a `Status:` line in `desc`), the REST
  `experimental` field the web UI renders as a chip, and the reference docs
  (marker in the command table, admonition on the command — or once on the
  module, when the module itself carries the flag). Drop the flag once the
  options, keywords and output have settled — that is the only thing it
  promises. A zip bundle declares the same key at the top level of its
  `module.json`.
- **A new module with settings gets a page in the web UI**: a folder
  `web/src/modules/<Module>/` whose `index.ts` exports a `ModulePage`, listed
  in `web/src/modules/registry.ts`. A handful of keys in one section is a
  `simplePage()` (`kit/SimplePage.tsx`, see `CheckHyperV`); anything more is a
  `Panel` built on `usePanel` + `PanelShell` (see `CheckDisk`). Put the keys
  in a `KeyTable` with the agent's defaults and pass `handledKeys:
  tableKeys(TABLE)`; lists (`/settings/<x>/files`, targets, ...) go in
  `collections` with an `Editor` that reads and writes through
  `useStagedSettings()` (`kit/staging.ts`), so its rows wait for the page's
  Save like the fields do. `src/modules/registry.test.ts` fails for a module
  the reference documents with settings but no page, and for a key a page
  names that the reference does not have - so re-extract the reference
  (`docs/reference/<Module>.yaml`) with the module. Expert mode (the generic
  schema form) is the fallback for out-of-tree modules, not a substitute for
  a page. Do not register UI with `add_templates()`: nothing reads it.
- Cross-platform data acquisition uses the platform shim: platform-neutral
  sources plus an `if(WIN32) … _win.cpp else() … _linux.cpp` split in
  `CMakeLists.txt` (an `elseif(APPLE) … _darwin.cpp` branch joins it with the
  first Darwin reader), behind a shared filter/interface header (see
  `CheckDisk`). The suffix says what the file itself reads: `_unix` is POSIX
  and compiles on Linux and macOS alike (`file_finder_unix.cpp`;
  `software_facts_unix.cpp` is portable glue whose dpkg/rpm/pacman readers
  live in `check_installed_software.cpp`), `_linux` reads procfs, sysfs or
  `mntent` (`check_drive_linux.cpp`), `_darwin` reads sysctl, Mach or IOKit.
  Keep the check logic, keyword registry and output builders
  platform-neutral, and put a new data source in its own suffixed file rather
  than behind `#ifdef` in a shared one. One reader still sits inline behind
  `#ifndef WIN32` - `check_mount.cpp`'s mntent walk - and it is the seam a
  macOS port splits out first, not a pattern to copy. CheckSystemUnix shows
  the finished shape: `*_source_linux.cpp` / `*_source_darwin.cpp` pairs
  behind the check headers.
- Packaging: modules self-install via `NSCP_INSTALL_MODULE()` (pulled in by
  `include(${BUILD_CMAKE_FOLDER}/module.cmake)` in the module's `CMakeLists.txt`),
  so Linux CPack (DEB/RPM/ZIP) packages them automatically. The **Windows MSI
  does not** — add a `<File>` entry to `installers/installer-NSCP/Product.wxs`
  under `<Component Id="Plugins">` (the "Check Plugins" feature). Also add the
  module to the feature-hint map in `service/plugins/plugin_manager.cpp`, and
  (optionally, commented) to `files/NSC.dist`.
- A check is a `modern_filter` check: a `filter_obj` + a `filter_obj_handler`
  registering keywords (`registry_.add_string_var` / `add_int_var(...,type,...)`
  with `type_int`/`type_date`/`type_bool`, chaining `.add_int_perf("unit")` for
  perfdata), driven by `modern_filter::cli_helper` (`add_options(warn, crit,
  filter, syntax, empty_state)` + `add_syntax(top, detail, perf, empty, ok)`).
  See `CheckDisk/check_single_file.cpp` for a minimal template.
- **A `filter_obj` owns every value it exposes as a keyword.** Never store a
  reference, a raw pointer or a borrowed COM interface to data owned by the
  fetch loop that builds the record (`const load_entry &value;`,
  `IRegisteredTask *task;`). `modern_filter::match()` renders the detail line
  while the loop iteration is alive, but `warning`/`critical` are evaluated in
  `match_post()` after the loop has returned, so a borrowed field is read after
  its owner is gone. Copy the value (or hold a `CComPtr`). A sweep for
  `&\s*\w+;` members in `modules/**/filter*.hpp` is the quick check.
- **`loadModuleEx` must be safe to re-enter with `reloadStart`.** A settings
  reload calls it again on the live module while its worker threads are
  running. Anything that starts a thread or replaces a shared object must stop
  the old one first (`if (collector_) collector_->stop();`, as `NRPEServer`
  does with its server) or be gated on `mode == NSCAPI::normalStart`; a class
  owning a thread needs a destructor that stops it. Settings callbacks that
  append to a list must clear it first, or every reload duplicates the entries
  under the threads iterating them.
- **Never name a check keyword after a generic summary keyword.** These names
  are reserved by the filter engine (`generic_summary` in
  `parsers/where/filter_handler_impl.hpp`): `count`, `total`, `ok_count`,
  `warn_count`, `crit_count`, `problem_count`, `list`, `ok_list`, `warn_list`,
  `crit_list`, `problem_list`, `detail_list`, `sep`, `status`. A check keyword
  with one of these names half-works: it wins in `filter`/`warning`/`critical`
  and `detail-syntax`, but `top-syntax` resolves the generic summary value and
  the reference docs show the generic description instead of yours (the docs
  pipeline folds it into the common keywords). Pick a distinct name
  (`battery_status`, `updates`, `usage`, …); qualify with the check's noun when
  in doubt.
- Unit-test binaries have no generated module glue, so they must define the
  plugin singleton themselves (normally provided by `NSC_WRAP_DLL()`):
  `nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();`

## Metrics
- A module publishes metrics from `fetchMetrics()`, through the builder in
  `nscapi/nscapi_metrics_helper.hpp`:
  `metric(bundle, "physical.used").help("Physical memory in use").unit("bytes").gauge(v);`
  A new metric **declares at least `help`**, and `unit` whenever the value is
  measured in something. The bare `add_metric(bundle, key, value)` overloads
  still work and are kept for out-of-tree modules, but everything they produce
  is an anonymous gauge on `/api/v2/openmetrics`. `describe(bundle, "…")` gives
  a whole section one description, which every metric in it that declares none
  of its own inherits — the cheap way to describe a per-core or per-NIC family.
- The terminal call is the metric's **type**, and it is a real decision.
  `counter(v)` is only for a value that is monotonic for the lifetime of the
  process (jobs run, errors seen, `times_seen`); `gauge(v)` is for anything that
  can go down again, including names that read like counts (a per-second packet
  rate, the number of pending updates). A gauge read as a counter produces
  nonsense at every dip, so **check how the value is computed before typing it**
  — the WMI `Packets*Errors` fields are named like totals and are converted to
  per-second rates before they reach the bundle. `info(s)` is for a string; it
  becomes a label of the bundle's `_info` family.
- **Units are only declared where the value is measured in something**
  (`bytes`, `seconds`, `percent`, `celsius`, `milliseconds`, `mhz`). A
  per-second rate declares none: the exposition appends the unit to the family
  name, and `..._received_bytes` would claim the sample is a byte count. A key
  that already ends in its unit (`.%` sanitises to `_percent`, `current_mhz`)
  keeps the name it had, so declaring the unit there is free. So is `percent`
  on a key ending in `_pct`: the renderer keeps that name and leaves the
  `# UNIT` line off (`says_percent_already()` in `openmetrics_renderer.cpp`).
- **A metric measured once per instance says so with `instance()` and
  `label()`**, rather than pasting the instance into the key and letting it
  become a family name:
  `metric(cpu, "idle").instance("core 0").label("core", "0").unit("percent").gauge(v);`
  `instance()` composes the key exactly as the concatenation did, so every
  consumer that reads keys sees a byte-identical snapshot; `label()` is what
  turns N families into one family with N samples on `/api/v2/openmetrics`, and
  what splits a section's `_info` family into one series per instance. Use
  `key()` instead of `instance()` when the historical key does not put the
  instance first (a PDH counter puts it last).
- **A label value must mean the same thing on every platform.** Windows spells
  a CPU core `core 0` and Linux `core_0`; that difference belongs in the key,
  which is what `core_label()` strips, and must not reach the label, where it
  would make one core look like two across a fleet.
- **The key is the wire format.** `/api/v2/metrics`, `/metrics`, the web UI
  dashboard, Graphite, collectd and Python `submit_metrics` all read
  `Metric.key`; only the OpenMetrics renderer reads `desc`, `unit`, `dims` and
  `alias`. So metadata and labels never move a key, and a consumer that
  forwards numbers reads them through `nscapi::metrics::numeric_value()` rather
  than `has_gauge_value()` — otherwise retyping a metric as a counter silently
  drops it from that consumer. Never move a key to improve a metric name: name
  the family through the builder and let the renderer do the naming.

## Facts
- A module publishes facts from `fetchFacts(request, response)` through the
  builder in `nscapi/nscapi_facts_helper.hpp`, with `"facts": true` in
  `module.json`. A **scheduled** set is opt-in: it is enabled by a bool under
  the module's own `[/settings/<module>/facts]` section, defaulting to
  `false`, because it is stored in the document and uploaded to a fleet
  server. See `CheckTaskSched/task_facts.cpp` for a minimal producer.
- **An on-demand set** is for a listing too large or too volatile to keep (a
  counter catalog, a scripts folder). It is collected when its path is read,
  cached by the core for five seconds, and never stored, hashed or uploaded -
  so it has no enable switch. Declare it on every call with
  `response.on_demand("set.key")` (or `("set.key", true)` when it takes the
  rest of the path as `request.parameter()`), collect only when
  `request.is_demand() && request.demand() == id`, and set
  `"facts": "on-demand"` in `module.json` - without that the generated glue
  answers the core's `declare` probe for the module and the set is never
  found. See `scripts/script_facts.hpp` and `facts/pdh_facts.hpp`.
- **A module with both kinds returns before its scheduled sets on a demand or
  a `declare` probe** (`if (request.declare_only()) return;`), or the probe
  costs a full collection whose result is thrown away.
- **A parameter is remote input.** Match it against what the module itself
  enumerates and act on the enumerated value; never build a command line, a
  query or a path out of it (`pdh_facts::find_object`).
- **A fact producer owns what it returns**, the same rule a `filter_obj`
  follows: copy values out of the enumeration into a struct of `std::string`s
  and hand that to a platform-neutral `publish()`, which is also what makes
  the set testable off its platform.
- An on-demand set is read with `facts.get.<set>`, never with `facts.get`
  alone, so a new one needs no change in the controller - but it does need a
  line in `docs/docs/api/rest/facts.md` and `docs/docs/concepts/facts.md`
  saying which kind it is and why.

## Documentation for new commands
Every new check command needs, under `docs/samples/`:
- `<Module>_<command>_samples.md` — usage examples with real captured output.
- `<Module>_<command>_desc.md` — clarifying prose (suffix is `_desc`, not `_docs`).
- `<Module>_<command>_sources.yaml` — where the check reads its data from, what
  privilege that needs and what it depends on. Rendered as a "Data sources and
  privileges" table on the command's page and collected on
  `reference/data-sources.md`. The top level names platforms (`all` — the same
  on every platform the check runs on — `windows`, `linux`, `macos`), each a
  list of entries:
  `- {source: /sys/class/power_supply, provides: charge, privilege: none}`.
  `source` is required; `provides`, `note`, `without` (what happens when the
  privilege or a dependency is missing) are strings and `requires` a list of
  strings (external tool, service, package, kernel feature, OS version, remote
  endpoint). `privilege` is `none`, `elevated` or `conditional`, and is about
  the account the **agent** runs as, never the caller: `elevated` is
  Administrator/LocalSystem on Windows and root on Unix; `conditional` needs a
  `note` stating the condition (e.g. only a `/etc/shadow` keyword needs root).
  Derive every entry from the code, not from what the check ought to need, and
  **leave `privilege` out rather than guess** — a missing key renders as "not
  determined", which is honest; a wrong `none` is not. Validate with
  `python3 scripts/python/docs_sources.py --check` (schema, plus a file name
  that names no known command); the schema lives in that file. List only the
  platforms the check has a data source on: one that is compiled there but
  always answers "not supported" gets no entry, or the overview shows it as a
  platform whose privilege nobody worked out. The check warns about a sidecar
  whose command is not in `docs/reference/*.yaml` yet — it renders nowhere
  until the reference is re-extracted — and refuses one for a module the
  extractor does not document at all.

Headings inside these files must be `####` or deeper: the content is merged
into the generated reference page below a `### <command>` heading, so anything
shallower escapes its command in the page hierarchy. Don't add keyword tables
here — the generated "Filter keywords" section is the single source for those.

These are merged into the reference docs by the downstream `nscp-docs` build.
Scenario walkthroughs live in `docs/docs/scenarios/` and must be registered in
both `docs/mkdocs.yml` (nav) and `docs/docs/scenarios/index.md`.

Options shared by all filter checks (`filter`, `warning`, `top-syntax`, …, from
`modern_filter::cli_helper` / `add_help`) are folded out of the per-command
reference automatically: a marker line appended to their description in C++
("Common option for all filter checks." / "Common option for all commands.")
makes `docs_extract.py` store only `common_options: {name: default}` per query
and the full text once in `docs/reference/common-options.yaml`, rendered as the
shared `reference/common-options.md` page (generic filter keywords fold the same
way via `common_fields`). A check-specific option must NOT carry the marker —
its description then stays inline on the command's page.

## Integration tests
**Every new check command must have at least one test under `tests/` that
actually runs it and asserts on its output** — wherever it is at all possible to
exercise the check deterministically. This is in addition to the `_test.cpp`
unit test: the unit test covers the check's pure logic (rendering, thresholds,
parsing) in isolation, while the `tests/` test covers real command dispatch,
REST-style argument parsing and live data on the target OS. The test does **not**
have to go over REST — pick the lighter transport when it fits (see below). Add
the case to the module's existing suite (e.g. `checksystem-commands.test.ts`,
`checkdisk-commands.test.ts`), guarding OS-specific checks with
`if (!onWindows) return;` / `if (onWindows) return;`. When the machine may lack
the underlying data (hardware sensors, empty collectors), assert the documented
no-data contract (OK/UNKNOWN + message) rather than skipping, and pin
`warning=`/`critical=` so the result is deterministic regardless of host state.

Integration tests live under `tests/` (jest + ts-jest) and drive commands over
REST against a long-lived `nscp test` instance. Run them from `tests/`:
`NSCP_SKIP_DOCKER=1 NSCP_BIN=<path>/nscp npx jest --runInBand <pattern>`. Use the
REST path when the check reads the 1 Hz background collector (cpu, memory,
network, …) or when you are specifically verifying REST-specific argument
handling — most importantly that a valued boolean (`x=true`) is accepted (the
`bool_switch` trap above).

For a check that only needs its command exercised (and where standing up the
REST web server is undesirable or unavailable), the one-shot **client-query**
path works without a web server: `nscp client --module <Mod> --boot --query
<cmd> <k=v>…` (see `checkdisk-unix.test.ts`, `checksecurity.test.ts`). It still
passes `k=v` as single tokens, so it exercises the same REST-style argument
parsing; note its output is the raw Nagios `message|perfdata` with no
status-word prefix added.

## Changelog / release notes
Release notes follow the style of the GitHub releases (e.g.
https://github.com/mickem/nscp/releases/tag/0.12.5). Derive entries from
`git log <last-tag>..HEAD` and describe user-visible behaviour, not commits.
Structure:

```markdown
# <descriptive one-line title of the release theme>

<1–2 sentence intro paragraph summarising the major changes.>

## Highlights
- **<Bold lead-in>.** <One or two sentences.> Reference GitHub issues as `#NNN` when relevant.
- ... (4–8 bullets covering the headline items)

## Detailed changes

### <Area/module> — <short subject>
<Problem → solution prose.> Use tables for keyword/option/function lists and
fenced code blocks for command / INI examples. One `###` per notable change;
group minor items under a shared subsection (e.g. `### Bug fixes`).

## Upgrade notes
- **<Breaking change / migration>:** <what changed and what the user must do.>
  Call out breaking changes explicitly; note when the default install is unaffected.

**Full Changelog**: https://github.com/mickem/nscp/compare/<prev-tag>...<this-tag>
```

Conventions: title is a theme sentence, not a version number; lead each highlight
bullet with a **bold** phrase; prefer tables for option/keyword matrices; always
end with the compare link.

### Keep the docs upgrade/security pages in sync
Release notes live on GitHub and get buried over time, so two docs pages mirror
them durably. Whenever a change introduces a **breaking change, a behaviour
change that needs operator action, or a new/removed default**, add a
new file `docs/upgrades/next/<slug>.md` (the same content as the
release's `## Upgrade notes`) — **never edit `docs/docs/setup/upgrading.md`
itself**: it is a stub that the mkdocs hook `docs/hooks/notes.py` expands
from those files at build time, one file per note so parallel branches do not
conflict. The file carries a front matter with `modules:` (the module
directory names the change concerns, or an area: `core`, `filters`,
`packaging`, `docs` — the page filters on these, so tag exactly the modules a
reader must have enabled to be affected), an `action:` (`required` when
everyone running those modules must change something, `conditional` when only
setups using the described feature must check, `none` when informational) and
an `icon:`; the body starts with a bold title. Format and rules: `docs/upgrades/README.md`; validate with
`python3 docs/hooks/notes.py --check`. `next` is the bucket for everything that
has not shipped: it renders as *Unreleased* and sorts above every release, so
nobody has to guess the next version number while writing a note. Cutting a
release renames the directory to the version
(`git mv docs/upgrades/next docs/upgrades/0.19.0`) and rewrites any
`fixed_in: next` in `docs/security/` to match, in the release commit. **That
rename is the release trigger:** the merge that adds a new, untagged
`docs/upgrades/<version>/` directory is what `build-release.yml` builds, signs
and drafts as `<version>` (`.github/scripts/detect-release.sh`). So only the
release PR may add a version directory, it adds exactly one, and a late note
for a shipped release goes into that release's existing directory. Other
merges to main are built unsigned by `build-main.yml` and publish nothing.
Whenever a change is
**security-relevant** — including hardening handled without a CVE — also add
a security notice as a new file `docs/security/<slug>.md` (**never edit
`docs/docs/security/notices.md`**, the same hook assembles it): a front matter
with `title:`, `fixed_in:` (`next` until it ships), `severity:`, `modules:`,
`action:` and — only for a
published CVE/GHSA advisory — an `advisory:` block that becomes its row of
the advisories table (format: `docs/security/README.md`), and mark the
matching upgrade note with a 🔒 icon that links to it (the anchor is the
slug of the notice's title).

**New features get a note too, not only breaking changes.** Any branch with a
`feature:` commit — a new module, check, command, REST endpoint, grant, fact
set, platform or package — adds its own `docs/upgrades/next/<slug>.md` in the
same PR, with `action: none` when there is nothing to do (or `conditional`
when, say, a custom role needs a new grant to use it). These notes are what the
release notes and the *Unreleased* section are assembled from, so a feature
without one ships invisibly. A feature or fix that changes what an attacker or
an unprivileged caller can reach, or what data leaves the host, also gets a
`docs/security/<slug>.md` notice. Before opening or merging a PR, check
`git diff --name-only origin/main... -- docs/upgrades docs/security` is not
empty for such a branch, and run `python3 docs/hooks/notes.py --check`.

For an embargoed
fix, add these
entries **in the same branch/PR as the fix** so the notice becomes public only
when the fix does — never describe an unfixed issue on a page that ships ahead
of the patch.
