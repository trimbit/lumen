## Summary

<!-- Briefly describe what this pull request changes and why. -->

Fixes #

## Type of Change

- [ ] Bug fix
- [ ] New feature
- [ ] Documentation update
- [ ] Build / CI / Scripts
- [ ] Refactoring (no functional changes)

## Verification

Please check the validations you ran locally on macOS Apple Silicon:

- [ ] `./scripts/build.sh` succeeded cleanly
- [ ] `./scripts/test.sh` passed (isolated `HOME`, never raw `test_sunshine`)
- [ ] `node --test tests/web/*.mjs` passed
- [ ] `python3 -B -m unittest tests/scripts/test_sync_lumen_shared.py` passed
- [ ] `bash -n install.sh scripts/*.sh` passed

## Checklist

- [ ] Changes stay focused and follow existing project conventions
- [ ] Documentation updated where behavior or configuration changed
- [ ] No secrets, credentials, personal paths, or `sunshine_state.json` data included
- [ ] No `git submodule` entries introduced (`third-party/` is vendored)
- [ ] Contributions are compatible with `GPL-3.0-only`
