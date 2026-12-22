# NCPA golden responses

Responses recorded from a real NCPA agent (v3.1.2, stock `ncpa.cfg` with only
the token set, Linux). They are what the unit tests in
`modules/NCPAServer/ncpa_nodes_test.cpp` and `ncpa_check_test.cpp` hold the
NCPAServer module's built-in nodes to: the same keys, the same units, the same
status lines and perfdata, the same error bodies. The numbers are that host's
and mean nothing; the shape is the point.

`root-keys.json` is the list of top-level nodes rather than the whole tree,
which would be a snapshot of one machine's processes and services.

## Recording again

Run a real agent, then:

```
tests/fixtures/ncpa-golden/capture.sh https://127.0.0.1:5693 <token> tests/fixtures/ncpa-golden
```

Things the recording showed that the documentation does not say:

- The stock configuration has `default_units = Gi`, so `memory/virtual`
  answers in GiB unless the request names a unit.
- `check_ncpa.py` leaves `delta` out when it is off. A literal `delta=False`
  is read by the agent as "delta on" (any value is), so do not send it when
  recording.
- `cpu/user`, `cpu/system` and `cpu/idle` are milliseconds of CPU time, not
  percentages.
- A request without a token is answered with a redirect to the login page,
  not with JSON.

`tests/ncpa-client.test.ts` runs the stock `check_ncpa.py` from the same NCPA
release against NSClient++, which is the other half of the comparison.
