---
icon: "🔒"
modules: [CheckNet]
action: none
---
**`check_domain` caps the size of an RDAP answer on the EL9 packages too.**
Nothing to do. The EL9 (Rocky/RHEL 9) RPMs are built against Boost 1.75, where
an answer that declared a `Content-Length` over the 1 MB cap was read in full
instead of being refused. It is now refused there as on every other package,
with `exceeds the maximum size of 1048576 bytes`. See the
[security notice](../security/notices.md#check_domain-the-rdap-response-size-cap-was-not-applied-on-el9-packages).
