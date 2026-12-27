---
icon: "🐧"
modules: [CheckSystemUnix]
action: conditional
---
**check_process on Linux: full names and paths for processes the agent may not inspect.** When NSClient++ does not run as root it cannot read the executable of another user's process, and `check_process` used to fall back to the kernel's short name, which is cut at 15 characters: `systemd-journald` was `systemd-journal`, `systemd-networkd` was `systemd-network`, and `filename` was empty. The name is now completed from the command line when it was cut, and `filename` is the command line's first argument when that is the path of an executable file (`/sbin/init`), as psutil, and so NCPA, does it.

Only Linux agents not running as root are affected, and only filters on processes they cannot inspect. A filter written against the cut name (`exe = 'systemd-journal'`) no longer matches: use the full name. As the name always was, the fallback `filename` comes from the process's own command line, which the process controls, so do not rely on it to tell a process apart from one that imitates it.
