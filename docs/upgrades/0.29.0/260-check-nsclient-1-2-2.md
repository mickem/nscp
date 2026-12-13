---
icon: "🧰"
modules: [packaging]
action: none
---
**The bundled `check_nsclient` is upgraded to 1.2.2.** The client that ships
with the Windows MSI and zip and with the Linux packages can now show why a
check failed: `check_nsclient nsclient checks execute-with-context` runs a
check and, when it is not OK, prints the metrics and diagnostics the agent
recorded with the failure; `--context-file` on `checks execute` and
`checks execute-nagios` writes the same to a file; and `--llm` adds an
explanation from a language model (Claude, ChatGPT or a local Ollama, stored
with `check_nsclient llm login`, optionally capped with `--daily-limit`) below
the check's own output. `nsclient queries` is now called `nsclient checks`;
the old name still works. The Linux binary now needs glibc 2.28 where
1.2.0 needed 2.39, so it also runs on Rocky 9. Nothing to do. Reading the context needs the
`failures.list` grant on the agent, and with a hosted model the check's output
and that context leave your network - see
[Failure Context and LLM Explanations with check_nsclient](../scenarios/explained-checks.md).
