## Summary

<!-- Briefly describe what this PR changes and why. -->

## Verification Checklist

- [ ] Builds cleanly with `-std=c17 -Wall -Wextra -Werror -pedantic -O2` and zero third-party runtime dependencies.
- [ ] Passes `./mnai selftest` and `python3 tests/test_mnai.py` (and `ASan+UBSan` for any C changes).
- [ ] Preserves fail-closed security boundaries (no secret, path-normalization, symlink, or oracle regressions).
- [ ] Contains zero real secrets, credentials, tokens, or local host paths.
- [ ] Updates documentation, tests, and `CHANGELOG.md` as appropriate.
