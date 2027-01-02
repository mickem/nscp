import { ReactNode } from "react";
import { Alert, Box, Stack, Typography } from "@mui/material";

/** One group of suggestions. Without any it says `empty`, or is left out when that is "". */
export function SuggestionSection({
  title,
  empty,
  children,
}: {
  title: string;
  empty: string;
  children: ReactNode[];
}) {
  if (children.length === 0 && !empty) return null;
  return (
    <Stack spacing={1}>
      <Typography variant="h6" component="h2">
        {title}
      </Typography>
      {children.length === 0 && (
        <Typography variant="body2" color="text.secondary">
          {empty}
        </Typography>
      )}
      {children}
    </Stack>
  );
}

/** The presence probes that could not be asked, and why. */
export function SuggestionNotes({ notes }: { notes: string[] }) {
  if (notes.length === 0) return null;
  return (
    <Alert severity="info">
      Some of the host could not be looked at, so a suggestion may be missing:
      <Box component="ul" sx={{ m: 0, pl: 2 }}>
        {notes.map((note) => (
          <li key={note}>{note}</li>
        ))}
      </Box>
    </Alert>
  );
}
