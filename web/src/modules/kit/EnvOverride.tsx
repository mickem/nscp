// A setting whose value comes from an environment variable of the agent
// (NSCP_SETTINGS_...) instead of its configuration. The variable wins over
// whatever is stored, and the agent refuses to store a value for the key, so
// the page shows what is in effect and says where it comes from rather than
// offer an edit that could not be saved.
import { TextField } from "@mui/material";
import { ReactNode } from "react";
import { SettingsDescription, useGetSettingsDescriptionsQuery } from "../../api/api.ts";

// The description of `key` under `path` when the environment overrides it.
export function useEnvOverride(path: string, key: string): SettingsDescription | undefined {
  const { data } = useGetSettingsDescriptionsQuery();
  return data?.find((d) => d.path === path && d.key === key && !!d.overridden_by);
}

interface Props {
  label: ReactNode;
  // The variable the value comes from.
  variable: string;
  // The value in effect; masked by the agent when the key holds a secret.
  value: string;
}

export default function EnvOverriddenField({ label, variable, value }: Props) {
  return (
    <TextField
      label={label}
      value={value}
      variant="standard"
      fullWidth
      disabled
      helperText={`Set by the environment variable ${variable}, which overrides the configuration. Change the variable and restart the agent to change it.`}
    />
  );
}
