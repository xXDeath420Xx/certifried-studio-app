# Upstream patches

Changes made to OBS Studio files (33.0.3) that are committed in this repository.

Every other upstream change (rebranding, renames, asset swaps) is applied at build time by `certifried/build/rebrand.mjs` and is never committed.

| id | file | change | why |
|----|------|--------|-----|
| P1 | .gitignore | Added `!/certifried` to the allow-list block | OBS's .gitignore ignores all top-level folders not allow-listed |
