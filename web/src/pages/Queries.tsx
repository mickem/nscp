import Stack from "@mui/material/Stack";
import {
  AliasListItem,
  nsclientApi,
  useGetAliasesQuery,
  useGetModulesQuery,
  useGetQueriesQuery,
} from "../api/api.ts";
import {
  Box,
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableRow,
  TableSortLabel,
  Tooltip,
  Typography,
} from "@mui/material";
import { useNavigate } from "react-router";
import { Toolbar } from "../components/atoms/Toolbar.tsx";
import { Spacing } from "../components/atoms/Spacing.tsx";
import { RefreshButton } from "../components/atoms/RefreshButton.tsx";
import { useAppDispatch } from "../store/store.ts";
import Trail from "../components/atoms/Trail.tsx";
import FilterField from "../components/atoms/FilterField.tsx";
import ExperimentalChip from "../components/atoms/ExperimentalChip.tsx";
import { useCallback, useMemo, useState } from "react";
import { groupsOf } from "../modules/groups.ts";
import GroupChips from "../components/GroupChips.tsx";
import { countGroups, usePickedGroups } from "../modules/pickedGroups.ts";

type SortKey = "name" | "plugin" | "description";
type SortDir = "asc" | "desc";

// Generic row shape that covers both QueryListItem and AliasListItem.
interface Row {
  name: string;
  plugin: string;
  description: string;
  experimental: boolean;
}

export default function Queries() {
  const dispatch = useAppDispatch();
  const navigate = useNavigate();
  const { data: queries } = useGetQueriesQuery();
  const { data: aliases } = useGetAliasesQuery();
  // A query's group is its module's: the list of queries names the module
  // but not its category, so that is read off the module list.
  const { data: modules } = useGetModulesQuery({ all: true });
  const [filter, setFilter] = useState<string>("");
  const { picked, toggle: toggleGroup, clear: clearGroups } = usePickedGroups();

  const [querySort, setQuerySort] = useState<{ key: SortKey; dir: SortDir }>({
    key: "name",
    dir: "asc",
  });
  const [aliasSort, setAliasSort] = useState<{ key: SortKey; dir: SortDir }>({
    key: "name",
    dir: "asc",
  });

  const onRefresh = () => {
    dispatch(nsclientApi.util.invalidateTags(["Queries", "Aliases"]));
  };

  // Hide legacy `checkXXX` aliases - the canonical names use the underscored
  // `check_XXX` form. Anything that starts with `check` but isn't `check_...`
  // is treated as a legacy alias and excluded from the queries list.
  const isLegacyCheckAlias = (name: string) =>
    name.startsWith("check") && !name.startsWith("check_");

  const needle = filter.trim().toLowerCase();

  // The groups of the module a query or alias comes from. `plugin` is the
  // alias the module is loaded under, which is its name unless it was given
  // another, so a module answers to all three.
  const groupsOfPlugin = useMemo(() => {
    const byPlugin = new Map<string, string[]>();
    for (const m of modules ?? []) {
      const groups = groupsOf(m.metadata?.category);
      for (const key of [m.id, m.name, m.metadata?.alias]) if (key) byPlugin.set(key, groups);
    }
    return (plugin: string) => byPlugin.get(plugin) ?? groupsOf(undefined);
  }, [modules]);
  const inPicked = useCallback(
    (plugin: string) => picked.size === 0 || groupsOfPlugin(plugin).some((g) => picked.has(g)),
    [picked, groupsOfPlugin],
  );

  const visibleQueries = useMemo(() => (queries ?? []).filter((q) => !isLegacyCheckAlias(q.name)), [queries]);
  const visibleAliases = useMemo<AliasListItem[]>(
    () => (aliases ?? []).filter((a) => !isLegacyCheckAlias(a.name)),
    [aliases],
  );
  // Without the module list (not loaded yet, or not this user's to read)
  // nothing can be grouped, so no chips are offered.
  const groups = useMemo(
    () => (modules ? countGroups([...visibleQueries, ...visibleAliases].map((r) => groupsOfPlugin(r.plugin))) : []),
    [modules, visibleQueries, visibleAliases, groupsOfPlugin],
  );

  const sortRows = (rows: Row[], sort: { key: SortKey; dir: SortDir }) => {
    const dir = sort.dir === "asc" ? 1 : -1;
    return [...rows].sort((a, b) => {
      const av = (a[sort.key] ?? "").toLowerCase();
      const bv = (b[sort.key] ?? "").toLowerCase();
      if (av < bv) return -1 * dir;
      if (av > bv) return 1 * dir;
      return 0;
    });
  };

  const filteredQueries = useMemo<Row[]>(() => {
    const visible = visibleQueries.filter((q) => inPicked(q.plugin));
    const matched = needle
      ? visible.filter((q) =>
          // "experimental" matches as if it were a word in the row, so the
          // filter field doubles as a way to list what is still moving.
          [q.name, q.plugin, q.description, q.experimental ? "experimental" : ""].some((f) =>
            (f ?? "").toLowerCase().includes(needle),
          ),
        )
      : visible;
    return sortRows(matched, querySort);
  }, [visibleQueries, needle, querySort, inPicked]);

  const filteredAliases = useMemo<Row[]>(() => {
    const visible = visibleAliases.filter((a) => inPicked(a.plugin));
    const matched = needle
      ? visible.filter((a) =>
          [a.name, a.plugin, a.description, a.experimental ? "experimental" : ""].some((f) =>
            (f ?? "").toLowerCase().includes(needle),
          ),
        )
      : visible;
    return sortRows(matched, aliasSort);
  }, [visibleAliases, needle, aliasSort, inPicked]);

  const toggleSort = (
    current: { key: SortKey; dir: SortDir },
    set: (s: { key: SortKey; dir: SortDir }) => void,
    key: SortKey,
  ) => {
    if (current.key === key) {
      set({ key, dir: current.dir === "asc" ? "desc" : "asc" });
    } else {
      set({ key, dir: "asc" });
    }
  };

  const renderTable = (
    rows: Row[],
    sort: { key: SortKey; dir: SortDir },
    setSort: (s: { key: SortKey; dir: SortDir }) => void,
    emptyMessage: string,
  ) => (
    <Table size="small" sx={{ tableLayout: "fixed" }}>
      <TableHead>
        <TableRow>
          <TableCell sx={{ width: 280 }}>
            <TableSortLabel
              active={sort.key === "name"}
              direction={sort.key === "name" ? sort.dir : "asc"}
              onClick={() => toggleSort(sort, setSort, "name")}
            >
              Name
            </TableSortLabel>
          </TableCell>
          <TableCell sx={{ width: 200 }}>
            <TableSortLabel
              active={sort.key === "plugin"}
              direction={sort.key === "plugin" ? sort.dir : "asc"}
              onClick={() => toggleSort(sort, setSort, "plugin")}
            >
              Module
            </TableSortLabel>
          </TableCell>
          <TableCell>
            <TableSortLabel
              active={sort.key === "description"}
              direction={sort.key === "description" ? sort.dir : "asc"}
              onClick={() => toggleSort(sort, setSort, "description")}
            >
              Description
            </TableSortLabel>
          </TableCell>
        </TableRow>
      </TableHead>
      <TableBody>
        {rows.length === 0 && (
          <TableRow>
            <TableCell colSpan={3}>
              <Typography variant="body2" color="text.secondary">
                {emptyMessage}
              </Typography>
            </TableCell>
          </TableRow>
        )}
        {rows.map((row) => (
          <TableRow
            key={row.name}
            hover
            onClick={() => navigate(`/queries/${row.name}`)}
            sx={{ cursor: "pointer" }}
          >
            <TableCell sx={{ fontFamily: "monospace" }}>
              <Stack direction="row" spacing={1} sx={{ alignItems: "center" }}>
                <span>{row.name}</span>
                {row.experimental && <ExperimentalChip dense />}
              </Stack>
            </TableCell>
            <TableCell>
              <Typography variant="body2" color="text.secondary">
                {row.plugin}
              </Typography>
            </TableCell>
            <TableCell>
              <Tooltip title={row.description || ""} placement="top-start" arrow>
                <Typography
                  variant="body2"
                  color="text.secondary"
                  sx={{
                    overflow: "hidden",
                    textOverflow: "ellipsis",
                    whiteSpace: "nowrap",
                  }}
                >
                  {row.description}
                </Typography>
              </Tooltip>
            </TableCell>
          </TableRow>
        ))}
      </TableBody>
    </Table>
  );

  return (
    <Stack direction="column" spacing={3}>
      <Toolbar>
        <Trail title="Queries" />
        <Spacing />
        <FilterField value={filter} onChange={setFilter} placeholder="Filter checks..." />
        {(needle || picked.size > 0) && (
          <Typography variant="body2" color="text.secondary">
            {filteredQueries.length + filteredAliases.length}/{visibleQueries.length + visibleAliases.length}
          </Typography>
        )}
        <RefreshButton onRefresh={onRefresh} />
      </Toolbar>
      {groups.length > 0 && (
        <GroupChips groups={groups} picked={picked} onToggle={toggleGroup} onClear={clearGroups} label="Query groups" />
      )}

      <Box>
        <Typography variant="overline" color="text.secondary" sx={{ pl: 1 }}>
          Queries{queries ? ` (${filteredQueries.length})` : ""}
        </Typography>
        {renderTable(
          filteredQueries,
          querySort,
          setQuerySort,
          needle
            ? `No queries match "${filter}".`
            : picked.size > 0
              ? "No queries in the groups picked."
              : "No queries available.",
        )}
      </Box>

      <Box>
        <Typography variant="overline" color="text.secondary" sx={{ pl: 1 }}>
          Aliases{aliases ? ` (${filteredAliases.length})` : ""}
        </Typography>
        {renderTable(
          filteredAliases,
          aliasSort,
          setAliasSort,
          needle
            ? `No aliases match "${filter}".`
            : picked.size > 0
              ? "No aliases in the groups picked."
              : aliases
              ? "No aliases configured."
              : "Loading aliases...",
        )}
      </Box>
    </Stack>
  );
}
