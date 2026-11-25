## Summary

<!-- What does this change and why? Link the issue (Fixes #123). -->

## Testing

<!-- Commands you ran and their results. New test ids (Txx). For render/display/touch/power
     changes: board variant (-1.75 / -1.75C) and the serial benchmark summary (`b`). -->

## Checklist

- [ ] `./tests/run_tests.sh` passes (100 %)
- [ ] `OE_SANITIZE=1 ./tests/run_tests.sh` passes
- [ ] `idf.py build` succeeds with no new warnings
- [ ] New behavior is covered by a regression test that fails without the change
- [ ] Every frame stays < 16 ms and idle draws 0 frames (hardware numbers above, or "no board")
- [ ] `CHANGELOG.md` `[Unreleased]` updated (or `skip-changelog` label: docs/CI/tests only)
- [ ] Docs updated (`docs/STATE_MACHINES.md` if a state, invariant or bug status changed)
- [ ] No LVGL / `Arduino_GFX` / Waveshare BSP code or dependencies added
