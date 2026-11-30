import Stack from "@mui/material/Stack";
import {
  nsclientApi,
  useGetAliasesQuery,
  useGetModulesQuery,
  useGetQueriesQuery,
} from "../api/api.ts";
import {
  Box,
  Chip,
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
import type { SvgIconComponent } from "@mui/icons-material";
import { useCallback, useMemo, useState } from "react";
import { groupsOf } from "../modules/groups.ts";
import GroupChips from "../components/GroupChips.tsx";
import { CountedGroup, countGroups, usePicked, usePickedGroups } from "../modules/pickedGroups.ts";
import { aliasTarget, CHECK_TAGS, checkIcon, checkTags, CheckTagId, moduleIcon } from "../modules/catalog.ts";

type SortKey = "name" | "plugin" | "description";
type SortDir = "asc" | "desc";

// Generic row shape that covers both QueryListItem and AliasListItem.
interface Row {
  name: string;
  plugin: string;
  description: string;
  experimental: boolean;
  // What the row is about and where that lives: itself and its own module
  // for a query; for an alias the command it stands for and that command's
  // module, when its description says and the command is listed. Tags, icon
  // and group are read off these.
  subject: string;
  home: string;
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
  // Tags are the web UI's own (modules/catalog.ts): what a check is about.
  const { picked: pickedTags, toggle: toggleTag, clear: clearTags } = usePicked("tag");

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
  const moduleOfPlugin = useMemo(() => {
    const byPlugin = new Map<string, { groups: string[]; icon: SvgIconComponent }>();
    for (const m of modules ?? []) {
      const module = { groups: groupsOf(m.metadata?.category), icon: moduleIcon(m.id, m.metadata?.category) };
      for (const key of [m.id, m.name, m.metadata?.alias]) if (key) byPlugin.set(key, module);
    }
    return (plugin: string) => byPlugin.get(plugin);
  }, [modules]);
  const groupsOfPlugin = useCallback(
    (plugin: string) => moduleOfPlugin(plugin)?.groups ?? groupsOf(undefined),
    [moduleOfPlugin],
  );
  const inPicked = useCallback(
    (row: Row) =>
      (picked.size === 0 || groupsOfPlugin(row.home).some((g) => picked.has(g))) &&
      (pickedTags.size === 0 || checkTags(row.subject).some((t) => pickedTags.has(t))),
    [picked, pickedTags, groupsOfPlugin],
  );
  // What the text filter reads of a row: its tags count as words in it, as
  // "experimental" does, so typing "disk" finds the disk checks too.
  const matches = useCallback(
    (row: Row) =>
      [
        row.name,
        row.plugin,
        row.description,
        row.experimental ? "experimental" : "",
        ...checkTags(row.subject).flatMap((t) => [t, CHECK_TAGS[t].label]),
      ].some((f) => (f ?? "").toLowerCase().includes(needle)),
    [needle],
  );

  const visibleQueries = useMemo<Row[]>(
    () =>
      (queries ?? [])
        .filter((q) => !isLegacyCheckAlias(q.name))
        .map((q) => ({ ...q, subject: q.name, home: q.plugin })),
    [queries],
  );
  const visibleAliases = useMemo<Row[]>(() => {
    // Looked up among all the queries, the legacy names included: an alias
    // may well stand for one.
    const pluginOf = new Map((queries ?? []).map((q) => [q.name, q.plugin]));
    return (aliases ?? [])
      .filter((a) => !isLegacyCheckAlias(a.name))
      .map((a) => {
        const subject = aliasTarget(a.description) ?? a.name;
        return { ...a, subject, home: pluginOf.get(subject) ?? a.plugin };
      });
  }, [aliases, queries]);
  // Without the module list (not loaded yet, or not this user's to read)
  // nothing can be grouped, so no chips are offered.
  const groups = useMemo(
    () => (modules ? countGroups([...visibleQueries, ...visibleAliases].map((r) => groupsOfPlugin(r.home))) : []),
    [modules, visibleQueries, visibleAliases, groupsOfPlugin],
  );

  // The tags to offer: those a check listed here carries, with how many.
  const tags = useMemo<CountedGroup[]>(() => {
    const rows = [...visibleQueries, ...visibleAliases].map((r) => checkTags(r.subject));
    return (Object.keys(CHECK_TAGS) as CheckTagId[])
      .map((id) => ({ id, ...CHECK_TAGS[id], count: rows.filter((t) => t.includes(id)).length }))
      .filter((t) => t.count > 0);
  }, [visibleQueries, visibleAliases]);
  const narrowed = needle !== "" || picked.size > 0 || pickedTags.size > 0;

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
    const visible = visibleQueries.filter(inPicked);
    return sortRows(needle ? visible.filter(matches) : visible, querySort);
  }, [visibleQueries, needle, querySort, inPicked, matches]);

  const filteredAliases = useMemo<Row[]>(() => {
    const visible = visibleAliases.filter(inPicked);
    return sortRows(needle ? visible.filter(matches) : visible, aliasSort);
  }, [visibleAliases, needle, aliasSort, inPicked, matches]);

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
          <TableCell sx={{ width: 320 }}>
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
          <TableCell sx={{ width: 200 }}>Tags</TableCell>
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
            <TableCell colSpan={4}>
              <Typography variant="body2" color="text.secondary">
                {emptyMessage}
              </Typography>
            </TableCell>
          </TableRow>
        )}
        {rows.map((row) => {
          // A check the catalog does not know gets its module's icon, and
          // the default one when the module is not known either.
          const Icon = checkIcon(row.subject, moduleOfPlugin(row.home)?.icon);
          return (
          <TableRow
            key={row.name}
            hover
            onClick={() => navigate(`/queries/${row.name}`)}
            sx={{ cursor: "pointer" }}
          >
            <TableCell sx={{ fontFamily: "monospace" }}>
              <Stack direction="row" spacing={1} sx={{ alignItems: "center" }}>
                <Icon fontSize="small" color="action" />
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
              <Stack direction="row" spacing={0.5} useFlexGap sx={{ flexWrap: "wrap" }}>
                {checkTags(row.subject).map((t) => (
                  <Chip
                    key={t}
                    label={CHECK_TAGS[t].label}
                    size="small"
                    color={pickedTags.has(t) ? "primary" : "default"}
                    variant={pickedTags.has(t) ? "filled" : "outlined"}
                    onClick={(e) => {
                      // The row opens the check; the tag only filters.
                      e.stopPropagation();
                      toggleTag(t);
                    }}
                  />
                ))}
              </Stack>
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
          );
        })}
      </TableBody>
    </Table>
  );

  return (
    <Stack direction="column" spacing={3}>
      <Toolbar>
        <Trail title="Queries" />
        <Spacing />
        <FilterField value={filter} onChange={setFilter} placeholder="Filter checks..." />
        {narrowed && (
          <Typography variant="body2" color="text.secondary">
            {filteredQueries.length + filteredAliases.length}/{visibleQueries.length + visibleAliases.length}
          </Typography>
        )}
        <RefreshButton onRefresh={onRefresh} />
      </Toolbar>
      {groups.length > 0 && (
        <GroupChips groups={groups} picked={picked} onToggle={toggleGroup} onClear={clearGroups} label="Query groups" />
      )}
      {tags.length > 0 && (
        <GroupChips groups={tags} picked={pickedTags} onToggle={toggleTag} onClear={clearTags} label="Query tags" />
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
            : narrowed
              ? "No queries in the groups and tags picked."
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
            : narrowed
              ? "No aliases in the groups and tags picked."
              : aliases
              ? "No aliases configured."
              : "Loading aliases...",
        )}
      </Box>
    </Stack>
  );
}
