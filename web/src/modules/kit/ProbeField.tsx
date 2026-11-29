// A setting typed as a name - a server, a database, a script - with the names
// the agent can see offered beside it, from a discovery probe.
//
// The field stays free text: a suggestion is a shortcut, never a constraint,
// so a name the probe does not know (a server that is down right now, a
// script not written yet) can still be typed. The probe runs the first time
// the list is opened, not when the page loads - listing can cost a connection
// or a directory walk, and some (PDH counters) take long the first time - and
// its answer is kept for the page. A probe that fails or finds nothing leaves
// the field as it is, with the reason under it.
import { Autocomplete, Stack, TextField, Typography } from "@mui/material";
import { ReactNode, useState } from "react";
import { useRunDiscoveryProbeMutation } from "../../api/api.ts";
import { DiscoveryRecord, probeFieldReason } from "../../common/discovery.ts";
import { NO_AUTOFILL } from "./noAutofill.ts";
import type { Panel } from "./usePanel.ts";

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
  disabled?: boolean;
  autoFocus?: boolean;
}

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
  disabled,
  autoFocus,
}: Props) {
  const [runProbe, { isLoading }] = useRunDiscoveryProbeMutation();
  const [suggestions, setSuggestions] = useState<Suggestion[] | undefined>(undefined);
  const [reason, setReason] = useState<string>("");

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
      setSuggestions(list);
      setReason(list.length === 0 ? "No suggestions: the agent found none; type it." : "");
    } else {
      setSuggestions([]);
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
      onInputChange={(_, next) => onChange(next)}
      onOpen={() => void load()}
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

/** A ProbeField bound to one key of a module page's table. */
export function ProbeKeyField({
  panel,
  path,
  k,
  ...rest
}: Omit<Props, "value" | "onChange" | "disabled"> & { panel: Panel; path: string; k: string }) {
  return (
    <ProbeField {...rest} value={panel.value(path, k)} onChange={(v) => panel.set(path, k, v)} disabled={panel.busy} />
  );
}
