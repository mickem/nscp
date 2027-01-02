/** A small feed in the shape docs/hooks/notes.py writes, for the tests. */
export const sampleFeed = {
  schema: 1,
  page: "https://nsclient.org/setup/upgrading/",
  areas: { service: ["core", "filters", "packaging"], docs: ["docs"] },
  names: { CheckSystemUnix: "CheckSystem" },
  versions: [
    {
      version: "next",
      released: false,
      notes: [
        {
          id: "docs-build",
          title: "The documentation builds with a newer mkdocs.",
          icon: "",
          modules: ["docs"],
          action: "none",
          security: false,
          body: "**The documentation builds with a newer mkdocs.** Nothing to do.",
        },
        {
          id: "unix-memory",
          title: "check_memory reads cgroup limits.",
          icon: "",
          modules: ["CheckSystemUnix"],
          action: "required",
          security: false,
          body: "**`check_memory` reads cgroup limits.** Only on Linux.",
        },
      ],
    },
    {
      version: "0.31.0",
      released: true,
      notes: [
        {
          id: "cpu-keywords",
          title: "check_cpu renames a keyword.",
          icon: "💥",
          modules: ["CheckSystem"],
          action: "required",
          security: false,
          body: "**`check_cpu` renames a keyword.** Replace `load` with `usage`, see the [reference](https://nsclient.org/reference/check/CheckSystem/).",
        },
        {
          id: "settings-engine",
          title: "The settings engine reports unknown keys.",
          icon: "🔧",
          modules: ["core"],
          action: "none",
          security: false,
          body: "**The settings engine reports unknown keys.** Nothing to do.",
        },
      ],
    },
    {
      version: "0.30.2",
      released: true,
      notes: [
        {
          id: "nrpe-hardening",
          title: "NRPE hardening: a new expose version setting.",
          icon: "🔒",
          modules: ["NRPEServer"],
          action: "conditional",
          security: true,
          body: "**NRPE hardening: a new `expose version` setting.** Set it to `false` to hide the version.",
        },
      ],
    },
    {
      version: "0.30.1",
      released: true,
      notes: [
        {
          id: "old-news",
          title: "Already installed.",
          icon: "",
          modules: ["core"],
          action: "required",
          security: false,
          body: "**Already installed.** Behind the reader.",
        },
        {
          id: "graphite",
          title: "Graphite paths change.",
          icon: "",
          modules: ["GraphiteClient"],
          action: "required",
          security: false,
          body: "**Graphite paths change.** Only with GraphiteClient.",
        },
      ],
    },
  ],
};

export const sampleModules = [
  {
    id: "CheckSystem",
    name: "CheckSystem",
    title: "",
    description: "",
    enabled: true,
    loaded: true,
    experimental: false,
    metadata: {},
  },
  {
    id: "NRPEServer",
    name: "NRPEServer",
    title: "",
    description: "",
    enabled: true,
    loaded: false,
    experimental: false,
    metadata: {},
  },
  {
    id: "GraphiteClient",
    name: "GraphiteClient",
    title: "",
    description: "",
    enabled: false,
    loaded: false,
    experimental: false,
    metadata: {},
  },
];
