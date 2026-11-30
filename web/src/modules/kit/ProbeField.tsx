// A setting typed as a name - a server, a database, a script - with the names
// the agent can see offered beside it, from a discovery probe.
//
// The field stays free text: a suggestion is a shortcut, never a constraint,
// so a name the probe does not know (a server that is down right now, a
// script not written yet) can still be typed. The probe runs the first time
// the list is opened, not when the page loads - listing can cost a connection
// or a directory walk, and some (PDH counters) take long the first time. A
// successful answer is kept until `cacheKey` changes (a page passes its saved
// settings, so saving a new connection asks again); a failure is not kept, so
// opening the list again - after saving the module, say - asks again. A probe
// that fails or finds nothing leaves the field as it is, with the reason under
// it.
import { Autocomplete, createFilterOptions, Stack, TextField, Typography } from "@mui/material";
import { ReactNode, useMemo, useState } from "react";
import { useRunDiscoveryProbeMutation } from "../../api/api.ts";
import { DiscoveryRecord, probeFieldReason } from "../../common/discovery.ts";
import { NO_AUTOFILL } from "./noAutofill.ts";
import type { Panel } from "./usePanel.ts";
import { scopeNote } from "./changes.ts";
import { ScopeToggle } from "./ValueField.tsx";

interface Suggestion {
  value: string;
  detail: string;
}

export interface ProbeSource {
  /** The discovery probe, e.g. `mssql.databases`. */
  probe: string;
  /** The module that answers it, by name; also what the reason names. */
  module: string;
  /** What a record puts in the field: its id unless said otherwise. */
  pick?: (record: DiscoveryRecord) => string;
  /** A short description shown beside a suggestion. */
  detail?: (record: DiscoveryRecord) => string;
}

interface Props extends ProbeSource {
  label: string;
  help?: ReactNode;
  value: string;
  onChange: (value: string) => void;
  monospace?: boolean;
  multiline?: boolean;
  disabled?: boolean;
  autoFocus?: boolean;
  /** Drops a kept answer when it changes: what the probe reads from. */
  cacheKey?: string;
}

const typedFilter = createFilterOptions<Suggestion>({ stringify: (o) => `${o.value} ${o.detail}` });

export default function ProbeField({
  label,
  help,
  value,
  onChange,
  probe,
  module,
  pick = (r) => r.id,
  detail,
  monospace,
  multiline,
  disabled,
  autoFocus,
  cacheKey = "",
}: Props) {
  const [runProbe, { isLoading }] = useRunDiscoveryProbeMutation();
  // Only a successful answer is kept, with the key it was asked under.
  const [answer, setAnswer] = useState<{ key: string; suggestions: Suggestion[] } | undefined>(undefined);
  const [reason, setReason] = useState<string>("");
  // Opening the list shows every suggestion; it narrows once the user types,
  // rather than filtering on whatever the field already holds.
  const [typed, setTyped] = useState(false);
  const suggestions = answer && answer.key === cacheKey ? answer.suggestions : undefined;

  const load = async () => {
    if (suggestions !== undefined || isLoading) return;
    const result = await runProbe({ probe, module });
    if ("data" in result && result.data) {
      const seen = new Set<string>();
      const list: Suggestion[] = [];
      for (const r of result.data.records) {
        const v = pick(r);
        if (!v || seen.has(v)) continue;
        seen.add(v);
        list.push({ value: v, detail: detail ? detail(r) : "" });
      }
      setAnswer({ key: cacheKey, suggestions: list });
      setReason(list.length === 0 ? "No suggestions: the agent found none; type it." : "");
    } else {
      setAnswer(undefined);
      setReason(probeFieldReason("error" in result ? result.error : undefined, module));
    }
  };

  const status = isLoading ? "Looking up suggestions…" : reason;
  const helper =
    help || status ? (
      <>
        {help}
        {help && status ? " " : null}
        {status && <em>{status}</em>}
      </>
    ) : undefined;

  return (
    <Autocomplete<Suggestion, false, false, true>
      freeSolo
      // The arrow says there is a list to open; a free-text field hides it.
      forcePopupIcon
      options={suggestions ?? []}
      loading={isLoading}
      disabled={disabled}
      inputValue={value}
      onInputChange={(_, next, why) => {
        if (why === "input") setTyped(true);
        onChange(next);
      }}
      onOpen={() => {
        setTyped(false);
        void load();
      }}
      filterOptions={(options, state) => (typed ? typedFilter(options, state) : options)}
      getOptionLabel={(o) => (typeof o === "string" ? o : o.value)}
      renderOption={(props, o) => {
        const { key, ...rest } = props as typeof props & { key: string };
        return (
          <li key={key} {...rest}>
            <Stack>
              <Typography variant="body2" sx={monospace ? { fontFamily: "monospace" } : undefined}>
                {o.value}
              </Typography>
              {o.detail && (
                <Typography variant="caption" color="text.secondary">
                  {o.detail}
                </Typography>
              )}
            </Stack>
          </li>
        );
      }}
      renderInput={(params) => (
        <TextField
          {...params}
          label={label}
          variant="standard"
          helperText={helper}
          autoFocus={autoFocus}
          multiline={multiline}
          slotProps={{
            ...params.slotProps,
            htmlInput: {
              ...params.slotProps.htmlInput,
              ...NO_AUTOFILL,
              style: monospace ? { fontFamily: "monospace" } : undefined,
            },
          }}
        />
      )}
      fullWidth
    />
  );
}

/**
 * A ProbeField bound to one key of a module page's table, with the
 * Default / Local switch KeyField gives a key the agent can inherit. The
 * suggestions are asked for again once the page's settings are saved, since
 * a probe reads the saved ones.
 */
export function ProbeKeyField({
  panel,
  path,
  k,
  help,
  ...rest
}: Omit<Props, "value" | "onChange" | "disabled" | "cacheKey"> & { panel: Panel; path: string; k: string }) {
  const state = panel.get(path, k);
  const saved = useMemo(() => JSON.stringify(panel.stored ?? []), [panel.stored]);
  const field = (
    <ProbeField
      {...rest}
      help={
        state.scope ? (
          <>
            {help}
            {help ? " " : null}
            {scopeNote(state.scope)}
          </>
        ) : (
          help
        )
      }
      value={state.value}
      onChange={(v) => panel.set(path, k, v)}
      disabled={panel.busy}
      cacheKey={saved}
    />
  );
  if (!state.scope) return field;
  const scope = state.scope;
  return (
    <Stack direction="row" spacing={1.5} sx={{ alignItems: "flex-start", width: "100%" }}>
      <Stack sx={{ flexGrow: 1, minWidth: 0 }}>{field}</Stack>
      <Stack sx={{ pt: 2 }}>
        <ScopeToggle
          label={rest.label}
          scope={scope}
          onChange={(s) => panel.setScope(path, k, s)}
          disabled={panel.busy}
        />
      </Stack>
    </Stack>
  );
}
