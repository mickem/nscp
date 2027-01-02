import {
  Divider,
  List,
  ListItem,
  ListItemText,
  ListSubheader,
  Stack,
  ToggleButton,
  ToggleButtonGroup,
  Tooltip,
  Typography,
} from "@mui/material";
import { useMemo, useState } from "react";
import CollapsibleCard from "./atoms/CollapsibleCard.tsx";
import { overrideNote } from "../modules/kit/envOverrides.ts";
import { SettingsDescription, useGetSettingsDescriptionsQuery, useUpdateSettingsMutation } from "../api/api.ts";
import {
  effectiveDefault,
  gateOn,
  groupMetricsLevels,
  INHERIT,
  LEVELS,
  LevelSection,
  sectionLevel,
} from "../common/metricsLevels.ts";

/**
 * How much of its metrics each module publishes: off, summary or full, set
 * per module with a per-section override.
 *
 * Like the fact sets, the setting lives with the module that honours it -
 * `[/settings/system/windows/metrics]`, `[/settings/disk/metrics]` - and the
 * widget finds those sections rather than listing them: every settings
 * section whose path ends in `/metrics` and which carries a `default` key
 * whose default is a level. The second half matters: a `/metrics` section can
 * mean something else entirely (CollectdClient keeps its metric mappings in
 * one), and only a section with a level for its default is this setting.
 *
 * `default` is the module-wide level; every other key is one section of the
 * module's metrics (`cpu`, `network`, `io`, ...) and is empty to inherit it.
 */

function Description({ entry }: { entry: SettingsDescription }) {
  return (
    <>
      {entry.title !== "" && (
        <Typography variant="caption" sx={{ fontWeight: "bold", display: "block" }}>
          {entry.title}
        </Typography>
      )}
      <Typography variant="caption">{entry.description}</Typography>
    </>
  );
}

interface LevelRowProps {
  section: LevelSection;
  entry: SettingsDescription;
  choices: readonly string[];
  current: string;
  disabled: boolean;
  onPick: (value: string) => void;
  secondary?: string;
}

function LevelRow({ section, entry, choices, current, disabled, onPick, secondary }: LevelRowProps) {
  return (
    <ListItem
      disableGutters
      secondaryAction={
        <ToggleButtonGroup
          size="small"
          exclusive
          value={current}
          // Set by a variable of the agent: shown, not picked.
          disabled={disabled || !!entry.overridden_by}
          // Qualified with the module: two modules can each have a `default`
          // and, between the Windows and Unix system modules, a `cpu`.
          aria-label={`${section.owner} ${entry.key}`}
          onChange={(_event, next: string | null) => {
            // A click on the button that is already pressed would clear it;
            // there is no "no level", so that is not a change.
            if (next !== null && next !== current) onPick(next);
          }}
          sx={{ "& .MuiToggleButton-root": { px: 1, py: 0.25, textTransform: "none" } }}
        >
          {choices.map((c) => (
            <ToggleButton key={c} value={c}>
              {c}
            </ToggleButton>
          ))}
        </ToggleButtonGroup>
      }
    >
      <Tooltip placement="top" title={<Description entry={entry} />}>
        <ListItemText
          primary={entry.key}
          secondary={entry.overridden_by ? overrideNote(entry.overridden_by) : secondary}
          sx={{ pr: 34 }}
        />
      </Tooltip>
    </ListItem>
  );
}

export default function MetricsLevelsWidget() {
  const { data: descriptions } = useGetSettingsDescriptionsQuery();
  const sections = useMemo(() => groupMetricsLevels(descriptions ?? []), [descriptions]);
  const [updateSettings] = useUpdateSettingsMutation();
  // Keyed by path and key: two rows can be in flight at once.
  const [pending, setPending] = useState<Record<string, boolean>>({});

  // Nothing loaded has a level to set; an empty card would read as a list
  // that failed to load.
  if (sections.length === 0) return null;

  const write = async (entry: SettingsDescription, value: string) => {
    const id = `${entry.path}/${entry.key}`;
    setPending((state) => ({ ...state, [id]: true }));
    try {
      await updateSettings({ path: entry.path, key: entry.key, value }).unwrap();
    } finally {
      setPending((state) => ({ ...state, [id]: false }));
    }
  };
  const busy = (entry: SettingsDescription) => pending[`${entry.path}/${entry.key}`] === true;

  // A module with a switch for collecting metrics at all: `off` is that
  // switch, so polling stops with it, and a level turns it back on. The level
  // key keeps what it held, which is what the switch on the module's own page
  // comes back to.
  const pickDefault = async (section: LevelSection, value: string) => {
    const gate = section.gate;
    if (gate === undefined) return write(section.default, value);
    if (value === "off") return write(gate, "false");
    await write(section.default, value);
    if (!gateOn(section)) await write(gate, "true");
  };

  return (
    // Folded by default, unlike the fact sets: on this page the snapshot
    // below is what most visits are for, and the levels are set once.
    <CollapsibleCard title="Metrics levels" storageKey="metrics.levels" defaultExpanded={false}>
      {/* The same rule as the fact sets: writing the setting is not
          publishing, the module re-reads it when the configuration is saved
          and reloaded. */}
      <Typography variant="body2" color="text.secondary">
        Full publishes everything, summary only each section's totals, off nothing. A section set to inherit follows its
        module's default. Collectors and checks are not affected. A change takes effect when the configuration is saved
        and reloaded.
      </Typography>
      <Stack divider={<Divider />} sx={{ mt: 1 }}>
        {sections.map((section) => {
          const fallback = effectiveDefault(section);
          const collecting = gateOn(section);
          return (
            <List
              key={section.path}
              dense
              disablePadding
              subheader={
                <ListSubheader disableGutters sx={{ bgcolor: "transparent", lineHeight: 2.5 }}>
                  <Stack direction="row" spacing={1} sx={{ alignItems: "baseline" }}>
                    <Typography variant="subtitle2" color="text.primary">
                      {section.owner}
                    </Typography>
                    <Typography variant="caption" color="text.secondary" sx={{ fontFamily: "monospace" }}>
                      {section.path}
                    </Typography>
                  </Stack>
                </ListSubheader>
              }
            >
              <LevelRow
                section={section}
                entry={section.default}
                choices={LEVELS}
                current={fallback}
                disabled={
                  busy(section.default) ||
                  (section.gate !== undefined && (busy(section.gate) || !!section.gate.overridden_by))
                }
                onPick={(value) => void pickDefault(section, value)}
                secondary={
                  collecting
                    ? "every section without a level of its own"
                    : "the module is not collecting metrics; pick a level to turn it on"
                }
              />
              {section.sections.map((entry) => {
                const current = sectionLevel(entry);
                return (
                  <LevelRow
                    key={entry.key}
                    section={section}
                    entry={entry}
                    choices={[INHERIT, ...LEVELS]}
                    current={current}
                    // Nothing is published while the module collects nothing,
                    // so a section's level has no effect to show.
                    disabled={busy(entry) || !collecting}
                    // Inherit is the empty value, which is what the agent
                    // reads as "no level of its own".
                    onPick={(value) => void write(entry, value === INHERIT ? "" : value)}
                    secondary={
                      !collecting ? "off with the module" : current === INHERIT ? `inherits ${fallback}` : undefined
                    }
                  />
                );
              })}
            </List>
          );
        })}
      </Stack>
    </CollapsibleCard>
  );
}
