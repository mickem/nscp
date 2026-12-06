import { Chip } from "@mui/material";
import Stack from "@mui/material/Stack";
import { CountedGroup } from "../modules/pickedGroups.ts";

interface Props {
  groups: CountedGroup[];
  picked: Set<string>;
  onToggle: (id: string) => void;
  onClear: () => void;
  label: string;
}

// A row of chips that narrow a list to the groups (or tags) picked.
export default function GroupChips({ groups, picked, onToggle, onClear, label }: Props) {
  return (
    <Stack
      direction="row"
      spacing={1}
      useFlexGap
      sx={{ flexWrap: "wrap", px: 2, pt: 1 }}
      role="group"
      aria-label={label}
    >
      {groups.map((g) => (
        <Chip
          key={g.id}
          icon={g.icon ? <g.icon fontSize="small" /> : undefined}
          label={`${g.label} (${g.count})`}
          color={picked.has(g.id) ? "primary" : "default"}
          variant={picked.has(g.id) ? "filled" : "outlined"}
          onClick={() => onToggle(g.id)}
          aria-pressed={picked.has(g.id)}
        />
      ))}
      {picked.size > 0 && <Chip label="All" variant="outlined" onClick={onClear} />}
    </Stack>
  );
}
