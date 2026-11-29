import { useMemo, useState } from "react";
import {
  Box,
  InputAdornment,
  Stack,
  Table,
  TableBody,
  TableCell,
  TableContainer,
  TableHead,
  TableRow,
  TextField,
  Typography,
} from "@mui/material";
import SearchIcon from "@mui/icons-material/Search";
import { cellText, DISCOVERY_ROW_LIMIT, DiscoveryRecord, matchesFilter, recordColumns } from "../common/discovery.ts";

interface Props {
  records: DiscoveryRecord[];
  /** Makes each row a button; the picker uses it. */
  onPick?: (record: DiscoveryRecord) => void;
  /** Starts the filter with this text, e.g. what is already typed. */
  initialFilter?: string;
  autoFocus?: boolean;
  maxHeight?: number | string;
}

/** A probe's records as a filterable table. */
export default function DiscoveryRecords({ records, onPick, initialFilter = "", autoFocus, maxHeight = 480 }: Props) {
  const [filter, setFilter] = useState(initialFilter);
  const columns = useMemo(() => recordColumns(records), [records]);
  const matching = useMemo(() => records.filter((r) => matchesFilter(r, filter)), [records, filter]);
  const shown = matching.slice(0, DISCOVERY_ROW_LIMIT);

  return (
    <Stack spacing={1}>
      <Stack direction="row" spacing={2} sx={{ alignItems: "center" }}>
        <TextField
          size="small"
          placeholder="Filter, e.g. processor time"
          value={filter}
          autoFocus={autoFocus}
          onChange={(e) => setFilter(e.target.value)}
          sx={{ flexGrow: 1 }}
          slotProps={{
            input: {
              startAdornment: (
                <InputAdornment position="start">
                  <SearchIcon fontSize="small" />
                </InputAdornment>
              ),
            },
            htmlInput: { "aria-label": "Filter records" },
          }}
        />
        <Typography variant="body2" color="text.secondary" sx={{ whiteSpace: "nowrap" }}>
          {matching.length === records.length
            ? `${records.length} records`
            : `${matching.length} of ${records.length} records`}
          {matching.length > shown.length && `, first ${shown.length} shown`}
        </Typography>
      </Stack>
      <TableContainer sx={{ maxHeight }}>
        <Table size="small" stickyHeader>
          <TableHead>
            <TableRow>
              {columns.map((c) => (
                <TableCell key={c}>{c}</TableCell>
              ))}
            </TableRow>
          </TableHead>
          <TableBody>
            {shown.map((record, index) => (
              <TableRow
                key={`${record.id}-${index}`}
                hover={onPick !== undefined}
                onClick={onPick ? () => onPick(record) : undefined}
                sx={onPick ? { cursor: "pointer" } : undefined}
              >
                {columns.map((c) => (
                  <TableCell key={c} sx={c === "id" ? { fontFamily: "monospace" } : undefined}>
                    {cellText(record[c])}
                  </TableCell>
                ))}
              </TableRow>
            ))}
          </TableBody>
        </Table>
      </TableContainer>
      {shown.length === 0 && (
        <Box sx={{ py: 2 }}>
          <Typography variant="body2" color="text.secondary">
            {records.length === 0 ? "The probe answered with no records." : "Nothing matches the filter."}
          </Typography>
        </Box>
      )}
    </Stack>
  );
}
