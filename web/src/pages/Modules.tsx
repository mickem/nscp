import Stack from "@mui/material/Stack";
import {
  DiscoveryRecommendation,
  ModuleListItem,
  nsclientApi,
  useGetDiscoveryRecommendationsQuery,
  useGetModulesQuery,
} from "../api/api.ts";
import { Chip, List, ListItem, ListItemButton, ListItemIcon, ListItemText, Tooltip, Typography } from "@mui/material";
import TravelExploreIcon from "@mui/icons-material/TravelExplore";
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
import { useCallback, useMemo, useState } from "react";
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
  // What the agent recognised on the host. Behind discovery.run, which most
  // roles lack: without it (or on an older agent) the list simply has no
  // marks, so any error is ignored here.
  const { data: recommended } = useGetDiscoveryRecommendationsQuery();
  const found = useMemo(() => {
    const byModule = new Map<string, DiscoveryRecommendation>();
    // Only what was found here: the baseline modules every host is offered
    // would mark CheckSystem and CheckDisk on every agent.
    for (const r of recommended?.recommendations ?? []) {
      if (!r.baseline) byModule.set(r.module.toLowerCase(), r);
    }
    return byModule;
  }, [recommended]);
  const foundFor = useCallback(
    (m: ModuleListItem) => found.get(m.id.toLowerCase()) ?? found.get(m.name.toLowerCase()),
    [found],
  );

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
      // So is "found", for what the agent recognised on this host.
      [m.name, m.id, m.description, m.experimental ? "experimental" : "", foundFor(m) ? "found" : ""].some((f) =>
        (f ?? "").toLowerCase().includes(needle),
      ),
    );
  }, [modules, needle, picked, foundFor]);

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
          const recommendation = foundFor(module);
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
                      {recommendation && (
                        <Tooltip
                          arrow
                          title={
                            <>
                              {recommendation.evidence}
                              {recommendation.commands.length > 0 && (
                                <>
                                  <br />
                                  Checks: {recommendation.commands.join(", ")}
                                </>
                              )}
                            </>
                          }
                        >
                          <Chip
                            label="Found on this host"
                            aria-label={`Found on this host: ${recommendation.evidence}`}
                            size="small"
                            color="info"
                            variant="outlined"
                            icon={<TravelExploreIcon />}
                          />
                        </Tooltip>
                      )}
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
