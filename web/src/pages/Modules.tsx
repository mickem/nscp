import Stack from "@mui/material/Stack";
import { ModuleListItem, nsclientApi, useGetModulesQuery } from "../api/api.ts";
import { List, ListItem, ListItemButton, ListItemIcon, ListItemText, Tooltip, Typography } from "@mui/material";
import { useNavigate } from "react-router";
import { Toolbar } from "../components/atoms/Toolbar.tsx";
import { Spacing } from "../components/atoms/Spacing.tsx";
import { RefreshButton } from "../components/atoms/RefreshButton.tsx";
import { useAppDispatch } from "../store/store.ts";
import CheckIcon from "@mui/icons-material/Check";
import DoneAllIcon from "@mui/icons-material/DoneAll";
import CheckBoxOutlineBlankIcon from "@mui/icons-material/CheckBoxOutlineBlank";
import Trail from "../components/atoms/Trail.tsx";
import ExperimentalChip from "../components/atoms/ExperimentalChip.tsx";
import FilterField from "../components/atoms/FilterField.tsx";
import { useMemo, useState } from "react";
import { groupsOf } from "../modules/groups.ts";
import { moduleIcon } from "../modules/catalog.ts";
import GroupChips from "../components/GroupChips.tsx";
import { countGroups, usePickedGroups } from "../modules/pickedGroups.ts";

export default function Modules() {
  const dispatch = useAppDispatch();
  const navigate = useNavigate();
  const { data: modules } = useGetModulesQuery({ all: true });
  const [filter, setFilter] = useState<string>("");
  const { picked, toggle: toggleGroup, clear: clearGroups } = usePickedGroups();

  const onRefresh = () => {
    dispatch(nsclientApi.util.invalidateTags(["Modules"]));
  };
  // Whether the module is running, shown at the end of its row.
  const getState = (module: ModuleListItem) =>
    module?.loaded && module?.enabled ? (
      <Tooltip title="Loaded and enabled">
        <DoneAllIcon color="success" />
      </Tooltip>
    ) : module?.loaded ? (
      <Tooltip title="Loaded, but not enabled">
        <CheckIcon color="warning" />
      </Tooltip>
    ) : (
      <Tooltip title="Not loaded">
        <CheckBoxOutlineBlankIcon color="disabled" />
      </Tooltip>
    );

  const needle = filter.trim().toLowerCase();
  const groups = useMemo(() => countGroups((modules ?? []).map((m) => groupsOf(m.metadata?.category))), [modules]);
  const filtered = useMemo(() => {
    if (!modules) return [];
    const inGroup =
      picked.size === 0 ? modules : modules.filter((m) => groupsOf(m.metadata?.category).some((g) => picked.has(g)));
    if (!needle) return inGroup;
    return inGroup.filter((m) =>
      // "experimental" is matched as if it were a word in the row, so the
      // filter field doubles as a way to list what is still moving.
      [m.name, m.id, m.description, m.experimental ? "experimental" : ""].some((f) =>
        (f ?? "").toLowerCase().includes(needle),
      ),
    );
  }, [modules, needle, picked]);

  return (
    <Stack direction="column">
      <Toolbar>
        <Trail title="Modules" />
        <Spacing />
        <FilterField value={filter} onChange={setFilter} placeholder="Filter modules" />
        {(needle || picked.size > 0) && (
          <Typography variant="body2" color="text.secondary">
            {filtered.length}/{modules?.length ?? 0}
          </Typography>
        )}
        <RefreshButton onRefresh={onRefresh} />
      </Toolbar>
      <GroupChips groups={groups} picked={picked} onToggle={toggleGroup} onClear={clearGroups} label="Module groups" />
      <List sx={{ width: "100%" }}>
        {filtered.length === 0 && (needle || picked.size > 0) && (
          <Typography variant="body2" color="text.secondary" sx={{ p: 2 }}>
            {needle ? `No modules match “${filter}”.` : "No modules in the groups picked."}
          </Typography>
        )}
        {filtered.map((module) => {
          const Icon = moduleIcon(module.id, module.metadata?.category);
          return (
            <ListItem key={module.id} alignItems="flex-start">
              <ListItemButton onClick={() => navigate(`/modules/${module.id}`)} dense>
                <ListItemIcon>
                  <Icon color={module.loaded ? "primary" : "disabled"} />
                </ListItemIcon>
                <ListItemText
                  primary={
                    <Stack direction="row" spacing={1} sx={{ alignItems: "center" }}>
                      <span>{module.name}</span>
                      {module.experimental && <ExperimentalChip dense />}
                    </Stack>
                  }
                  secondary={module.description}
                />
                {getState(module)}
              </ListItemButton>
            </ListItem>
          );
        })}
      </List>
    </Stack>
  );
}
