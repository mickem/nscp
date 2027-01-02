// A setting whose value comes from an environment variable of the agent
// (NSCP_SETTINGS_...) instead of its configuration. The variable wins over
// whatever is stored, and the agent refuses to store a value for the key, so
// the page shows what is in effect and says where it comes from rather than
// offer an edit that could not be saved.
import { TextField } from "@mui/material";
import { ReactNode } from "react";
import { overrideNote } from "./envOverrides.ts";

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
      helperText={`${overrideNote(variable)} Change the variable and restart the agent to change it.`}
    />
  );
}
