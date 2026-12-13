---
title: "check_domain: the RDAP response size cap was not applied on EL9 packages"
fixed_in: 0.29.0
severity: "Low (memory use; needs a hostile or compromised RDAP server)"
modules: [CheckNet]
action: none
---
`check_domain` reads RDAP answers through the HTTP client's strict fetch,
which refuses an answer larger than 1 MB. In packages built against Boost
older than 1.77 - the EL9 (Rocky/RHEL 9) RPMs, which use Boost 1.75 - that
cap was not applied to an answer that declared its size with
`Content-Length`: the whole body was read into memory, however large. Chunked
answers and answers ended by closing the connection were capped as intended,
and so was every answer on the other packages.

Reaching it takes an RDAP server that answers with an oversized body, over
HTTPS with a certificate the agent accepts, for a domain the agent is asked to
check. The cap is now applied on every supported Boost release, and the check
reports the answer as exceeding the maximum size.

**What to do:** nothing; upgrading is enough.
