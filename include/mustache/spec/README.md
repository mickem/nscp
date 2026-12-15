# Mustache specification cases

The conformance cases of the [Mustache specification](https://github.com/mustache/spec),
copied unchanged from `specs/*.json` at commit
`e8ec001db7f594521e773c34866aca2b5d6b0037` (after v1.4.3). They are test data
for `include/mustache/mustache.hpp` and are run by `mustache_spec_test.cpp`;
nothing here is compiled or shipped. Licence: MIT, see `LICENSE`.

Only the required modules are here: comments, delimiters, interpolation,
inverted sections, partials and sections. The optional ones (`~lambdas`,
`~inheritance`, `~dynamic-names`) describe features the engine does not
implement.

To update, replace the six files with upstream's and adjust the case counts in
`mustache_spec_test.cpp`, which exist so that a file losing cases is noticed.
