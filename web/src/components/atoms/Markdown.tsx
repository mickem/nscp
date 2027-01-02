import ReactMarkdown from "react-markdown";
import remarkGfm from "remark-gfm";
import { Box, Link } from "@mui/material";

/**
 * Markdown from outside the agent (the upgrade notes), rendered as React
 * elements: raw HTML in the source is dropped rather than inserted, and a
 * link opens in a new tab without telling the target where it came from.
 */
export default function Markdown({ children }: { children: string }) {
  return (
    <Box
      sx={{
        typography: "body2",
        overflowWrap: "anywhere",
        "& p": { mt: 0, mb: 1 },
        "& ul, & ol": { mt: 0, mb: 1, pl: 3 },
        "& code": { fontFamily: "monospace", fontSize: "0.85em", bgcolor: "action.hover", px: 0.5, borderRadius: 0.5 },
        "& pre": { bgcolor: "action.hover", p: 1, borderRadius: 1, overflowX: "auto" },
        "& pre code": { bgcolor: "transparent", p: 0 },
        "& table": { borderCollapse: "collapse", mb: 1, display: "block", overflowX: "auto" },
        "& th, & td": { border: 1, borderColor: "divider", px: 1, py: 0.5, textAlign: "left", verticalAlign: "top" },
        "& > :last-child": { mb: 0 },
      }}
    >
      <ReactMarkdown
        remarkPlugins={[remarkGfm]}
        components={{
          a: ({ href, children: text }) => (
            <Link href={href} target="_blank" rel="noopener noreferrer">
              {text}
            </Link>
          ),
        }}
      >
        {children}
      </ReactMarkdown>
    </Box>
  );
}
