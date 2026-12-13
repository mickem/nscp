# Failure Context and LLM Explanations with check_nsclient

**Goal:** When a check your monitoring server runs through `check_nsclient` does not come back OK, get *what the host looked like at that moment* with it — the metrics and diagnostics the agent recorded with the failure — and, if you want, an explanation written by a language model below the check's own output. No fleet server is involved: the monitoring server talks to the agent's REST API and, for the explanation, to the model.

<!-- @formatter:off -->
!!! tip
    The check's result stays the check's. The first line of the output, the performance data and the exit code are what the agent returned; the context and the explanation are added after them. The model is asked to explain one failure against the host's evidence, never to judge severity, and it has no tools and no way to act on a host.
<!-- @formatter:on -->
---

## How It Works

```mermaid
flowchart LR
    subgraph Mon [Monitoring server]
        N[Nagios / Icinga] --> C[check_nsclient<br/>checks execute-nagios --llm]
    end
    subgraph Host [Monitored host]
        Q[REST: run the check] --> F[(Failed checks log<br/>metrics + diagnostics)]
    end
    C -->|1. run check| Q
    C -->|2. not OK: read failure,<br/>context and facts| F
    C <-->|3. prompt / answer| L[Claude, ChatGPT<br/>or local Ollama]
    C -->|4. check output<br/>+ explanation| N
```

1. `check_nsclient` runs the check over the agent's REST API, exactly as `checks execute-nagios` always did.
2. If the result is not OK, it looks the failure up in the agent's [failed-check log](../api/rest/failures.md) and reads the metrics snapshot and diagnostics tables kept with it. An OK check is never looked up.
3. With `--llm`, that evidence and the host's inventory facts are sent to a language model: Claude, ChatGPT (or anything that speaks its API), or a model on your own network through Ollama.
4. The check is printed with the context or the explanation after it. The exit code is the check's.

There are three ways to use it, all under `check_nsclient nsclient checks`:

| Command                                    | What you get                                                                                   | Use it for                                    |
|--------------------------------------------|------------------------------------------------------------------------------------------------|-----------------------------------------------|
| `execute-with-context CHECK`               | The check, then the failure, the metrics and the diagnostics as tables (or one JSON document)  | Looking into a failing check from a terminal  |
| `execute-nagios --context-file FILE CHECK` | The check as usual; the same document written to `FILE` when the check fails                    | Keeping evidence for a ticket or a script     |
| `execute-nagios --llm CHECK`               | The check as usual, with a model's explanation as Nagios *long output*                          | An explanation in the monitoring system itself |

`--context-file` and `--llm` also work on `checks execute`, and can be combined.

### This, or the fleet server?

[Explaining Alerts with a Local LLM (Fleet)](fleet-llm-enrichment.md) answers the same question from a fleet server. The prompt, the answer format and the redaction are the same; what differs is who asks and when:

|                      | `checks execute-nagios --llm` (this page)                              | `fleet explain`                                                    |
|----------------------|------------------------------------------------------------------------|--------------------------------------------------------------------|
| Needs                | REST access from the monitoring server to each agent                   | A fleet server the agents are enrolled in                          |
| Works for            | Active checks run through `check_nsclient`                              | Any alert, however the result arrived (NRPE, passive, ...)         |
| Evidence             | Read from the agent right after the failure                            | The agent's latest report to the fleet server (one per interval)   |
| Model is called from | The monitoring server, by the user running the check                    | The fleet server                                                   |
| Asked                | Every time the check runs and is not OK                                 | When a handler asks: usually once per problem                      |

---

## Prerequisites

On the **monitored host**:

* NSClient++ 0.27.0 or later, with the `WEBServer` module enabled. That is the first release whose failed-check log keeps diagnostics as well as metrics.
* The modules of the checks you run (`CheckSystem`, `CheckDisk`, ...). They are also what fills the diagnostics tables.

On the **monitoring server**:

* [`check_nsclient`](https://github.com/mickem/check_nsclient) **newer than 1.2.0**. The commands on this page were added after that release, which is the one bundled with the NSClient++ packages at the time of writing — so the binary copied off an agent may be too old. `check_nsclient llm list` tells you: a version without these features does not know the `llm` command.
* Network access to the agent's REST port (8443 by default), and for `--llm` to the model: `api.anthropic.com`, `api.openai.com`, or your Ollama host.
* For a hosted model, an API key from the provider.

---

## Step 1 — Capture Evidence on the Agent

The failed-check log is on by default, but it keeps only the check's result. Turn the snapshots on in `nsclient.ini`:

```ini
[/settings/core/failed checks]
; Keep the metrics snapshot with each failed check.
capture metrics = true
; Leave out zeros, empty strings and values that restate others: a smaller
; snapshot leaves more of the model's context for what matters.
prune metrics = zeros, empty, duplicates
; Keep the diagnostics tables too.
capture diagnostics = true

; Windows: top processes and services in trouble.
[/settings/system/windows/diagnostics]
processes = true
services = true

; Linux: the same, plus journal errors.
[/settings/system/unix/diagnostics]
processes = true
services = true
errors = true

; Windows: service crash events and recent errors from the event log.
[/settings/eventlog/diagnostics]
services = true
errors = true

; The size of the usual growth spots (temp and log directories, page file).
[/settings/disk/diagnostics]
growth spots = true
```

A section for a platform the host is not on is unused. The keys take effect on a settings reload. Every table and its switch is listed under [Diagnostics](../api/rest/diagnostics.md); size limits and pruning are under [Failed checks](../api/rest/failures.md#configuration).

| Setting               | Why                                                                                                   |
|-----------------------|-------------------------------------------------------------------------------------------------------|
| `capture metrics`     | The numbers: *how much*. Without it the context says `No metrics captured (disabled)`.                |
| `capture diagnostics` | The names: *what*. This is what lets an explanation say `acme-indexer.exe` instead of "a process".    |

---

## Step 2 — Create a User for the Monitoring Server

Reading the failed-check log needs `failures.list`, which no built-in role except `full` carries. Give the monitoring server a role of its own rather than the admin password:

```
nscp web add-role --role explained --grant queries.execute,failures.list,facts.get,login.get
nscp web add-user --user nagios --role explained --password "<strong password>"
```

| Grant             | Used for                                                                                     |
|-------------------|----------------------------------------------------------------------------------------------|
| `queries.execute` | Running the check.                                                                           |
| `failures.list`   | Finding the failure and reading its context. Without it the check still runs (see Step 6).   |
| `facts.get`       | Only with `--llm`: the host's inventory goes into the prompt. Optional — without it the model is told the facts are missing. |
| `login.get`       | Lets `check_nsclient` log in and refresh its API token.                                      |

Restart the agent, or reload its settings, after adding the user.

<!-- @formatter:off -->
!!! warning "What `failures.list` shows"
    The log holds the output of every check the agent ran, for every caller, and with capture on the metrics and the names of running processes and services. Give the grant to the monitoring server's user, not to a role shared with others.
<!-- @formatter:on -->

---

## Step 3 — Log the Monitoring Server In

`check_nsclient` stores one profile per agent. The monitoring system runs its checks as its own user (`nagios`, `icinga`), so create the profile **as that user**:

```
sudo -u nagios check_nsclient nsclient auth login web01 \
    --url https://web01.example.com:8443 \
    --username nagios \
    --ca /etc/nagios/nsclient-ca.pem
Successfully logged in
```

Name the profile after the host as the monitoring system knows it, so a command definition can pass the host name as the profile. The password is prompted for; `CHECK_NSCLIENT_PASSWORD` in the environment answers the prompt in a script. The agent is chosen with `-p`/`--profile` on `nsclient`, *before* `checks` — it is not an option of the check.

<!-- @formatter:off -->
!!! warning "Credential store on a headless server"
    On Linux `check_nsclient` keeps the password and token in the Secret Service (for example `gnome-keyring`). It must be available to the `nagios` user in the environment the checks run from, not just in your interactive shell. See [Polled Passive Checks](nagios-result-cache.md#step-3-log-the-nagios-server-in) for the same requirement.
<!-- @formatter:on -->

---

## Step 4 — Look at a Failure with Its Context

Run a check that fails. Options of `check_nsclient` go **before** the check's name; everything after the name is passed to the check:

```
check_nsclient nsclient -p web01 checks execute-with-context check_uptime "warning=uptime < 5000000"
CRITICAL: uptime: 0:05h, boot: 2026-12-13 08:19:29 (local)|'uptime'=352s;5000000;86400

Failure 2 at 2026-Dec-13 08:25:21, run by WEBServer:nagios
Arguments: warning=uptime < 5000000

╭──────────────────────┬─────────────────────────────────────────────────────────────────────────────╮
│ index                │ 2                                                                           │
│ timestamp            │ 1797150321                                                                  │
│ metrics              │ captured (3s before)                                                        │
│ metrics snapshot     │ 14                                                                          │
│ metrics size         │ 10216                                                                       │
│ diagnostics          │ captured (3s before)                                                        │
│ diagnostics sections │ failures.recent, disk.growth_spots, processes.top_cpu, processes.top_memory │
╰──────────────────────┴─────────────────────────────────────────────────────────────────────────────╯

Metrics at the time of the failure:
╭───────────────────────────────────────────┬────────────────────────┬──────────────┬─────────╮
│ metric                                    │ value                  │ unit         │ type    │
├───────────────────────────────────────────┼────────────────────────┼──────────────┼─────────┤
│ disk.free./.total                         │ 270553174016           │ bytes        │ gauge   │
│ disk.free./.used                          │ 11795046400            │ bytes        │ gauge   │
│ system.cpu.total.total                    │ 2.0016415917916746     │ percent      │ gauge   │
│ system.mem.physical.total                 │ 16868581376            │ bytes        │ gauge   │
│ system.mem.physical.used                  │ 2238160896             │ bytes        │ gauge   │
│ system.uptime.boot                        │ 2026-12-13 08:19:30    │              │ info    │
│ ...                                       │                        │              │         │
╰───────────────────────────────────────────┴────────────────────────┴──────────────┴─────────╯

Diagnostics: disk.growth_spots (CheckDisk, captured 2026-12-13T08:23:47Z)
Size of the places that usually fill a disk: temp and log directories, page and swap files, shadow-copy storage
╭───────────────────┬──────┬──────────────┬──────╮
│ path              │ kind │ size (bytes) │ note │
├───────────────────┼──────┼──────────────┼──────┤
│ /tmp              │ temp │ 148725882    │      │
│ /var/tmp          │ temp │ 0            │      │
│ /var/log/nsclient │ logs │ 435          │      │
│ /var/log          │ logs │ 252331       │      │
╰───────────────────┴──────┴──────────────┴──────╯

Diagnostics: processes.top_cpu (CheckSystem, captured 2026-12-13T08:25:17Z, truncated)
The processes using the most CPU over the last second
...
```

(The metrics table is shortened here; the real one has a row per metric.) The exit code is the check's — 2 for this CRITICAL — so the command can stand in for `execute-nagios` anywhere.

Add `--json` or `--yaml` for one document instead of tables: `command`, `result` and `lines` as `execute-nagios --json` prints them, plus `failure` (the log entry) and `context` (the snapshots). When the context could not be fetched, `context_error` holds the reason. `--csv` cannot hold this document and is refused before the check runs.

### Keep it in a file instead

```
check_nsclient nsclient -p web01 checks execute-nagios \
    --context-file /var/tmp/web01-uptime.json check_uptime "warning=uptime < 5000000"
CRITICAL: uptime: 0:06h, boot: 2026-12-13 08:19:30 (local)|'uptime'=368s;5000000;86400
```

The output is the plain check, so this can be the service's check command. When the check fails, the JSON document described above is written to the file. When the check is OK the file is **not touched**, so a file from an earlier failure stays as it was — look at `failure.date` in it before trusting its age. If the context cannot be fetched, the reason goes to standard error and no file is written.

---

## Step 5 — Store a Model

Run this as the user the monitoring system runs checks as. The first profile stored is the default:

```
# Claude: the key is prompted for and kept in the system keyring
sudo -u nagios check_nsclient llm login claude --provider anthropic --daily-limit 200

# ChatGPT
sudo -u nagios check_nsclient llm login chatgpt --provider openai --model gpt-4o-mini --daily-limit 200

# A model on your own network: no key, nothing leaves it
sudo -u nagios check_nsclient llm login local --provider ollama --model llama3.1 --daily-limit 200
Stored ollama/llama3.1 as LLM profile 'local', at most 200 explanations a day (UTC)
```

| Provider                  | Endpoint                                     | Key        | Default model      |
|---------------------------|----------------------------------------------|------------|--------------------|
| `anthropic` (or `claude`) | `https://api.anthropic.com/v1/messages`      | required   | `claude-haiku-5-5` |
| `openai` (or `chatgpt`)   | `https://api.openai.com/v1/chat/completions` | required   | `gpt-4o-mini`      |
| `ollama`                  | `http://127.0.0.1:11434/api/chat`            | not needed | `llama3.1`         |

`--url` points a profile somewhere else: an Ollama on another host, or anything that speaks the OpenAI Chat Completions API (Azure OpenAI, vLLM, llama.cpp's server, an in-house gateway) with `--provider openai`. `check_nsclient llm list` shows what is stored and how much of each daily limit is used; `check_nsclient llm logout ID` removes a profile and its key.

```
check_nsclient llm list
╭───────┬──────────┬──────────┬────────────────────────┬─────────┬─────────────────────┬─────────╮
│ id    │ provider │ model    │ url                    │ api_key │ daily_limit         │ default │
├───────┼──────────┼──────────┼────────────────────────┼─────────┼─────────────────────┼─────────┤
│ local │ ollama   │ llama3.1 │ http://127.0.0.1:11434 │ none    │ 0 of 200 used today │ yes     │
╰───────┴──────────┴──────────┴────────────────────────┴─────────┴─────────────────────┴─────────╯
```

For a local model, give it a context window that fits the evidence — Ollama truncates a longer prompt silently. [Step 1 of the fleet guide](fleet-llm-enrichment.md#step-1-run-a-local-model) shows how.

<!-- @formatter:off -->
!!! note "Without a keyring"
    The same variables the fleet server reads work here: `LLM_PROVIDER`, `LLM_MODEL`, `LLM_BASE_URL` and `LLM_API_KEY`. With no stored profile they are the whole configuration; with one, each overrides that field of the profile. If `LLM_PROVIDER` names another provider than the profile, the profile's model, URL and key are not used. Without a stored profile there is no daily limit.
<!-- @formatter:on -->

<!-- @formatter:off -->
!!! warning "What is sent to the model"
    The check's output and arguments, the metrics snapshot, the diagnostics tables (process and service names, event log messages, paths) and the host's inventory. Values that look like credentials (`password=...`, `token: ...`, `Authorization: ...`, PEM private keys) are masked first, but that is a coarse filter, not a guarantee. With `anthropic` or `openai` this leaves your network; use `ollama` when it must not. `prune pattern` under `[/settings/core/failed checks]` keeps named metrics and tables on the host.
<!-- @formatter:on -->

---

## Step 6 — Explain a Failed Check

Add `--llm` (the default profile) or `--llm=ID` (another one; the `=` is required) before the check's name:

```
check_nsclient nsclient -p web01 checks execute-nagios --llm check_uptime "warning=uptime < 5000000"
WARNING: uptime: 1d 06:02h, boot: 2026-12-11 15:12:29 (local)|'uptime'=108132s;5000000;86400

Explanation: The host has been up for 1.25 days, which is below the 5000000s (about 58 days) warning threshold.

Likely causes:
  - The warning threshold is far above any normal uptime.

Suggested checks:
  - Check whether warning=uptime < 5000000 is the threshold you meant.

Explained by anthropic/claude-haiku-5-5 (confidence medium); check it against the evidence before acting on it.
```

This is a valid plugin output, laid out so a monitoring system reads it correctly:

* **The first line is the check's own** — status, message and performance data, unchanged. Alerts, notifications and dashboards show the real error, not a model's reading of it.
* **All performance data is on the first line.** When a check returns several lines, their performance data is joined onto the first one, so graphs keep working.
* **The explanation is long output** (`$LONGSERVICEOUTPUT$` in Nagios, the rest of `service.output` in Icinga 2). Each item is one line, and a `|` in the model's text is replaced with `/`, so the model cannot add performance data or break the parsing.

`checks execute --llm` shows the usual table with the explanation as extra rows. With `--json` or `--yaml` both commands print the check result with an `explanation` field (summary, relevant evidence, likely causes, suggested checks, confidence, provider and model); together with `--context-file` the explanation is written to the file as well.

### What happens when something is missing

A failed lookup or model call never changes the state the monitoring system sees:

| Situation                                   | Output                                                                                              | Exit code                |
|---------------------------------------------|-----------------------------------------------------------------------------------------------------|--------------------------|
| Check is OK                                 | The check. Nothing is looked up, no model is asked                                                  | 0                        |
| Model cannot be reached, or answers badly   | The check; `No explanation for check_uptime: could not reach the model provider: ...` on standard error (`explanation_error` in JSON) | The check's              |
| Daily limit used up                         | The check; the reason on standard error                                                             | The check's              |
| User lacks `failures.list`                  | The check; `No failure context: could not read the failed-check log: ... 403 Forbidden`. `--llm` still asks, from the check's output and the facts alone | The check's              |
| Capture is off on the agent                 | The check and the failure; `No metrics captured (disabled)`                                         | The check's              |
| **No model configured**, or `--llm=ID` names a profile that does not exist | `Error: No language model configured: ...` — the check is **not run** | 1                        |

The last row is the one to get right before `--llm` goes into a service definition: exit code 1 reads as WARNING. Store the profile as the monitoring user first (Step 5), and test with `sudo -u nagios`.

---

## Step 7 — Use It from Nagios

```
define command {
    command_name    check_nsclient_explained
    command_line    /usr/local/bin/check_nsclient nsclient --profile $ARG1$ checks execute-nagios --llm $ARG2$ $ARG3$
}

define service {
    use                     generic-service
    host_name               web01
    service_description     CPU Load
    check_command           check_nsclient_explained!web01!check_cpu!"warning=load > 80" "critical=load > 95"
}
```

Two settings in `nagios.cfg` decide whether this works:

* **`service_check_timeout`** is 60 seconds by default, and Nagios kills a check that runs longer. `check_nsclient` gives a model up to 120 seconds. A hosted model usually answers in a few seconds; with a local model on modest hardware, raise the timeout to `150`, or the service turns into a timeout instead of an explained failure.
* The explanation is in `$LONGSERVICEOUTPUT$`. Add that macro to the notification command to get it in the mail; the web UI shows it on the service's detail page.

The check runs — and asks the model — on every check interval while the service is not OK, including the soft-state retries. That is what `--daily-limit` on the profile is for (see Customisation).

### Use It from Icinga 2

```cfg
object CheckCommand "nsclient-explained" {
  command = [
    "/usr/local/bin/check_nsclient", "nsclient",
    "--profile", "$nsclient_profile$",
    "checks", "execute-nagios", "--llm", "$nsclient_check$"
  ]
  // A model may take longer than the default of one minute.
  timeout = 3m

  arguments = {
    "check-arguments" = {
      value = "$nsclient_arguments$"
      skip_key = true
    }
  }

  vars.nsclient_profile = "$host.name$"
}

apply Service "cpu" {
  check_command = "nsclient-explained"
  vars.nsclient_check = "check_cpu"
  vars.nsclient_arguments = [ "warning=load > 80", "critical=load > 95" ]
  assign where host.vars.nscp_rest == true
}
```

Create the agent profile and the LLM profile as the `icinga` user (`nagios` on Debian-family packages). Icinga Web shows the long output on the service. This definition follows the Nagios one above, which is the one that was run against an agent; adjust and test it on your Icinga 2 version.

---

## Expected Output

| Situation                                        | Result                                                                                                  |
|--------------------------------------------------|---------------------------------------------------------------------------------------------------------|
| Check OK                                         | One line, exit code 0; nothing else happens                                                              |
| Check fails, capture on, `execute-with-context`  | The check, `Failure N at ..., run by WEBServer:<user>`, a summary, the metrics and one table per diagnostics section |
| Check fails, `--llm`                             | The check, then `Explanation:`, `Likely causes:`, `Suggested checks:` and `Explained by <provider>/<model> (confidence ...)` |
| `capture metrics` off                            | `No metrics captured (disabled)`; an explanation then usually has confidence `low`                       |
| `capture diagnostics` off, or no tables enabled  | The explanation describes the reading ("CPU is at 97%") without naming what caused it                    |
| Explanation is vague although evidence is listed | A local model's context window cut the prompt — raise `num_ctx` (Step 5)                                  |

How the failure is found: before running the check, `check_nsclient` reads the newest index in the log; afterwards it takes the entry for that command or alias that is newer, has the same status and was dispatched by the WEB server at the top level. A failure of the same check that NRPE or the scheduler ran at the same moment is only used when there is no WEB server entry.

---

## Customisation

**Limit the cost.** A monitoring system runs `--llm` for every failing service on every interval, so a flapping service or an outage across many hosts adds up to a lot of paid model calls. `--daily-limit N` on `llm login` caps the requests a profile sends per UTC day:

* Every request sent counts, including ones that fail. An OK check is never sent and does not count.
* Once the limit is used up, the check is printed without an explanation until 00:00 UTC. The exit code is still the check's.
* The count is kept in `llm-usage.json` next to `check_nsclient`'s configuration file, per user, and locked while it is updated, so parallel checks cannot together go over the limit. Run `llm login` as the user the checks run as.
* `llm login` replaces the whole profile: give `--daily-limit` again when you change anything else about it.

**Only some services.** Explanations help most where the cause is on the host: CPU, memory, disk, services, event log. Keep plain `execute-nagios` for the rest, and for checks with a short interval.

**Explain once per problem instead.** To ask the model when a service reaches a hard state rather than on every failing check, keep the service on plain `execute-nagios` and run the `--llm` line from an event handler: it runs the check again and prints the explanation, which the handler files as a comment. The handlers in the [fleet guide](fleet-llm-enrichment.md#step-5-enrich-nagios) show how to file one; they ask a fleet server, so their `check_nsclient` line and the parsing of its answer need replacing.

**A different model per service.** Store several profiles and name one with `--llm=ID`: a small local model for routine checks, a larger hosted one for the services where the explanation matters.

**Evidence for a ticket.** `--context-file` with a per-service path (`/var/tmp/$HOSTNAME$-$SERVICEDESC$.json`) leaves the JSON of the last failure where a ticketing hook can attach it. Combined with `--llm`, the explanation is in the file too.

**Treat it as a hint.** The explanation is model-written text, and the evidence it reads includes log messages and service names that software on the host chose. The prompt treats everything from the host as untrusted data, so the worst a crafted event log message can do is mislead the explanation. Show it next to the alert; do not let anything act on it.

---

## Next Steps

- [Failed checks](../api/rest/failures.md) — the log the context comes from, its privileges, pruning and size budgets
- [Diagnostics](../api/rest/diagnostics.md) — every table, its columns and the switch that turns it on
- [Checking with failure context](https://github.com/mickem/check_nsclient/blob/main/docs/failure-context.md) — `check_nsclient`'s own reference for these commands
- [Explaining Alerts with a Local LLM (Fleet)](fleet-llm-enrichment.md) — the same explanation from a fleet server, for alerts that did not come through `check_nsclient`
- [Polled Passive Checks (Nagios Core)](nagios-result-cache.md) — the other way to drive checks through `check_nsclient`
