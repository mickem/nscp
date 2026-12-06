// Narrowing a list to module groups: which groups to offer, and which are
// picked. Drawn by components/GroupChips.tsx.
import type { SvgIconComponent } from "@mui/icons-material";
import { useMemo } from "react";
import { useSearchParams } from "react-router";
import { MODULE_GROUPS, OTHER_GROUP } from "./groups.ts";

export interface CountedGroup {
  id: string;
  label: string;
  count: number;
  icon?: SvgIconComponent;
}

// The groups to offer for a list: those something in it belongs to, each with
// how many, and Other only when needed. `groupIds` holds one entry per item:
// the groups that item is in.
export function countGroups(groupIds: string[][]): CountedGroup[] {
  return [...MODULE_GROUPS, OTHER_GROUP]
    .map((g) => ({ id: g.id, label: g.label, count: groupIds.filter((ids) => ids.includes(g.id)).length }))
    .filter((g) => g.count > 0);
}

// What is picked in a row of chips, kept in the URL (?group=a,b) so coming
// back to the list keeps it. Other parameters are left alone, so a page can
// have more than one row.
export function usePicked(param: string) {
  const [params, setParams] = useSearchParams();
  const picked = useMemo(() => new Set((params.get(param) ?? "").split(",").filter(Boolean)), [params, param]);
  const set = (next: Set<string>) =>
    setParams(
      (prev) => {
        const out = new URLSearchParams(prev);
        if (next.size > 0) out.set(param, [...next].join(","));
        else out.delete(param);
        return out;
      },
      { replace: true },
    );
  const toggle = (id: string) => {
    const next = new Set(picked);
    if (next.has(id)) next.delete(id);
    else next.add(id);
    set(next);
  };
  const clear = () => set(new Set());
  return { picked, toggle, clear };
}

export const usePickedGroups = () => usePicked("group");
