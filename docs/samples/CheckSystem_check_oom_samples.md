**Default check (a warning if anything was killed in the last hour):**

```
check_oom
OK: no process killed by the OOM killer in the last 1h|'oom_recent'=0;0 'oom_since_boot'=0
```

**After a kill, where the agent may read the kernel log:**

```
check_oom
WARNING: 1 process(es) killed by the OOM killer in the last 1h: python3.11 (19099)|'oom_recent'=1;0 'oom_since_boot'=1
```

**A shorter window, and critical for a process that matters:**

```
check_oom window=5m "crit=victims like 'python'"
CRITICAL: 1 process(es) killed by the OOM killer in the last 5m: python3.11 (19099)|'oom_recent'=1;0 'oom_since_boot'=1
```

**Without access to the kernel log, just after the agent started:**

```
check_oom window=1m
OK: no process killed by the OOM killer in the last 1m, 1 since boot, 1 at an unknown time before the agent started
```

**Without access to the kernel log, when a process has been killed since:**

```
check_oom window=1m
WARNING: 1 process(es) killed by the OOM killer in the last 1m (the kernel log, which has their names, cannot be read), 1 at an unknown time before the agent started
```
