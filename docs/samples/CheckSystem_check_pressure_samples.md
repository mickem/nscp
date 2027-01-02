**Default check (the 60 second averages, with all of them as performance data):**

```
check_pressure
OK: cpu 6.72% some, 0.00% full, memory 0.00% some, 0.00% full, io 14.39% some, 10.72% full|'cpu_full_avg10'=0% 'cpu_full_avg300'=0% 'cpu_full_avg60'=0% 'cpu_some_avg10'=9.27% 'cpu_some_avg300'=2.41% 'cpu_some_avg60'=6.72% 'memory_full_avg10'=0% 'memory_full_avg300'=0% 'memory_full_avg60'=0% 'memory_some_avg10'=0% 'memory_some_avg300'=0% 'memory_some_avg60'=0% 'io_full_avg10'=18.7% 'io_full_avg300'=4.99% 'io_full_avg60'=10.72% 'io_some_avg10'=26.11% 'io_some_avg300'=5.96% 'io_some_avg60'=14.39%
```

**Alert when the host is starved of memory:**

```
check_pressure "filter=resource = 'memory'" "warn=some_avg60 > 10" "crit=full_avg60 > 10"
OK: memory 0.00% some, 0.00% full|'memory_full_avg10'=0% 'memory_full_avg300'=0% 'memory_full_avg60'=0%;;10 'memory_some_avg10'=0% 'memory_some_avg300'=0% 'memory_some_avg60'=0%;10
```

**Different limits per resource in one check:**

```
check_pressure "warn=(resource = 'cpu' and some_avg300 > 50) or (resource = 'io' and full_avg300 > 40)" "crit=resource = 'memory' and full_avg60 > 10"
OK: cpu 4.08% some, 0.00% full, memory 0.00% some, 0.00% full, io 8.93% some, 6.70% full|'cpu_full_avg10'=0% 'cpu_full_avg300'=0%;40 'cpu_full_avg60'=0%;;10 'cpu_some_avg10'=0.46% 'cpu_some_avg300'=2.17%;50 'cpu_some_avg60'=4.08% 'memory_full_avg10'=0% 'memory_full_avg300'=0%;40 'memory_full_avg60'=0%;;10 'memory_some_avg10'=0% 'memory_some_avg300'=0%;50 'memory_some_avg60'=0% 'io_full_avg10'=1.16% 'io_full_avg300'=4.55%;40 'io_full_avg60'=6.7%;;10 'io_some_avg10'=1.53% 'io_some_avg300'=5.43%;50 'io_some_avg60'=8.93%
```

**Show all three averages, in the manner of a load average:**

```
check_pressure "filter=resource = 'io'" "detail-syntax=${resource} some ${some_avg10}/${some_avg60}/${some_avg300}, full ${full_avg10}/${full_avg60}/${full_avg300}"
OK: io some 1.53/8.93/5.43, full 1.16/6.70/4.55|'io_full_avg10'=1.16% 'io_full_avg300'=4.55% 'io_full_avg60'=6.7% 'io_some_avg10'=1.53% 'io_some_avg300'=5.43% 'io_some_avg60'=8.93%
```
