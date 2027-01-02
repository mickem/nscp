import {
  Settings,
  useDeleteSettingsMutation,
  useGetSettingsDescriptionsQuery,
  useUpdateSettingsMutation,
} from "../../api/api.ts";
import {
  Chip,
  IconButton,
  ListItem,
  ListItemButton,
  ListItemText,
  Stack,
  Switch,
  Tooltip,
  Typography,
} from "@mui/material";
import RestoreIcon from "@mui/icons-material/Restore";
import SettingsDialog from "./SettingsDialog.tsx";
import { MouseEvent, useState } from "react";
import { findFieldWidget } from "../../modules/registry.ts";
import { describeHostname, HOSTNAME_HELP } from "../../modules/kit/hostname.ts";
import { overrideNote } from "../../modules/kit/envOverrides.ts";

interface Props {
  path: string;
  setting: Settings;
  dense?: boolean;
}

export default function SettingsItem({ path, setting, dense = false }: Props) {
  const [show, setShow] = useState(false);
  const [resetting, setResetting] = useState(false);

  const { data: settingsDescriptions } = useGetSettingsDescriptionsQuery();
  const [deleteSettings] = useDeleteSettingsMutation();
  const [updateSettings] = useUpdateSettingsMutation();
  const [togglingBool, setTogglingBool] = useState(false);

  const description = settingsDescriptions?.find((s) => s.path === path && s.key === setting.key);
  const defaultValue = description?.default_value ?? "";
  // Set by a variable of the agent: the value in effect is the variable's,
  // and the row shows it without offering a change the agent would refuse.
  const variable = description?.overridden_by;
  const storedValue = variable ? (description?.value ?? "") : setting.value;
  // "modified" = there's a stored value AND it differs from the schema default.
  // An empty stored value is treated as "use the default" — not modified.
  const isModified = storedValue !== "" && storedValue !== defaultValue;
  const displayedValue = storedValue || defaultValue;
  const isBool = description?.type === "bool";
  const boolChecked = displayedValue.toLowerCase() === "true" || displayedValue === "1";

  const obfuscate = (v: string) => v.replace(/./g, "*");
  const title = description?.title || setting.key;
  const widget = findFieldWidget(path, setting.key);
  // A host name's description lists every placeholder; the row says what the
  // value reports, and the dialog offers the placeholders.
  const helpText =
    widget?.kind === "hostname"
      ? `${HOSTNAME_HELP} ${describeHostname(displayedValue)}`
      : description?.description;
  const secondaryText = variable ? `${overrideNote(variable)}\n${helpText ?? ""}`.trim() : helpText;
  const displayValue =
    description?.type === "password" ? obfuscate(displayedValue) : displayedValue;

  const onReset = async (e: MouseEvent) => {
    // Don't open the edit dialog when the user clicks the reset icon.
    e.stopPropagation();
    setResetting(true);
    try {
      await deleteSettings({ path: setting.path, key: setting.key }).unwrap();
    } finally {
      setResetting(false);
    }
  };

  const onToggleBool = async (next: boolean) => {
    setTogglingBool(true);
    try {
      await updateSettings({
        path: setting.path,
        key: setting.key,
        value: next ? "true" : "false",
      }).unwrap();
    } finally {
      setTogglingBool(false);
    }
  };

  const popup = show && (
    <SettingsDialog
      onClose={() => setShow(false)}
      path={setting.path}
      keyName={setting.key}
      value={setting.value}
      description={description}
    />
  );

  return (
    <>
      {popup}
      <ListItem key={setting.key} alignItems="flex-start" dense={dense} disableGutters>
        <ListItemButton onClick={variable ? undefined : () => setShow(true)} disableRipple={!!variable}>
          <ListItemText
            primary={title}
            secondary={secondaryText}
            slotProps={{
              secondary: { sx: { whiteSpace: "pre-wrap" } },
            }}
          />
          <Stack direction="row" spacing={1} sx={{ alignItems: "center", ml: 2, flexShrink: 0 }}>
            {isBool ? (
              <Switch
                edge="end"
                checked={boolChecked}
                disabled={togglingBool || !!variable}
                onClick={(e) => e.stopPropagation()}
                onChange={(e) => {
                  e.stopPropagation();
                  void onToggleBool(e.target.checked);
                }}
              />
            ) : (
              <Typography
                variant="body2"
                color="text.secondary"
                sx={{
                  maxWidth: 240,
                  overflow: "hidden",
                  textOverflow: "ellipsis",
                  whiteSpace: "nowrap",
                  fontFamily: "monospace",
                }}
              >
                {displayValue}
              </Typography>
            )}
            <Chip
              size="small"
              label={variable ? "environment" : isModified ? "modified" : "default"}
              variant={isModified || variable ? "filled" : "outlined"}
              color={variable ? "warning" : isModified ? "primary" : "default"}
            />
            {isModified && !variable && (
              <Tooltip title="Reset to default">
                <span>
                  <IconButton size="small" onClick={onReset} disabled={resetting}>
                    <RestoreIcon fontSize="small" />
                  </IconButton>
                </span>
              </Tooltip>
            )}
          </Stack>
        </ListItemButton>
      </ListItem>
    </>
  );
}
