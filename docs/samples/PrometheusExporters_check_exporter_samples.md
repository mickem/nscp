**Check every configured exporter: does it answer a scrape?**

```
check_exporter
OK: node: 2 lines in 1 ms|'node scrape_time'=1ms;5000
```

**An exporter that does not answer is CRITICAL:**

```
check_exporter
CRITICAL: blackbox: scrape failed: Failed to connect to 127.0.0.1:9115: Connection refused, node: 2 lines in 5 ms|'blackbox scrape_time'=0ms;5000 'node scrape_time'=5ms;5000
```

**One exporter, by name** (`exporter=` can be given more than once):

```
check_exporter exporter=node
OK: node: 2 lines in 1 ms|'node scrape_time'=1ms;5000
```

**Alert on a slow or an empty scrape:**

```
check_exporter exporter=node "warning=scrape_time > 500" "critical=lines < 1"
OK: node: 2 lines in 1 ms|'node lines'=2;;1 'node scrape_time'=1ms;500
```

**Show where an exporter is read from:**

```
check_exporter exporter=node "detail-syntax=${name} up=${up} lines=${lines} url=${url}"
OK: node up=1 lines=2 url=http://127.0.0.1:9100/metrics|'node scrape_time'=1ms;5000
```

**A name that is not configured is UNKNOWN:**

```
check_exporter exporter=nosuch
No exporter named 'nosuch' is configured
```
