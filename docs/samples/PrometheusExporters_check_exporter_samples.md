**Check every configured exporter: does it answer a scrape?**

```
check_exporter
OK: node: 2 series in 1 ms
```

**An exporter that does not answer is CRITICAL:**

```
check_exporter
CRITICAL: blackbox: scrape failed: Failed to connect to 127.0.0.1:9115: Connection refused, node: 2 series in 5 ms
```

**One exporter, by name** (`exporter=` can be given more than once):

```
check_exporter exporter=node
OK: node: 2 series in 1 ms
```

**Alert on a slow or an empty scrape as well:**

```
check_exporter exporter=node "warning=scrape_time > 500" "critical=series < 1"
OK: node: 2 series in 2 ms|'node scrape_time'=2ms;500 'node series'=2;;1
```

**Show where an exporter is read from:**

```
check_exporter exporter=node "detail-syntax=${name} up=${up} series=${series} url=${url}"
OK: node up=1 series=2 url=http://127.0.0.1:9100/metrics
```

**A name that is not configured is UNKNOWN:**

```
check_exporter exporter=nosuch
No exporter named 'nosuch' is configured
```
