## Summary

<!-- What does this change and why? Link the issue (Fixes #123). -->

## Testing

<!-- Commands you ran and their results. New test ids (Txx / Sxx). For render/display/touch/power
     changes: OE_BOARD id & hardware variant (e.g. waveshare_esp32s3_touch_amoled_175 / 1.75C) and
     the serial benchmark summary (`b`). -->

## Checklist

- [ ] `./tests/run_tests.sh` passes (100 %)
- [ ] `OE_SANITIZE=1 ./tests/run_tests.sh` passes
- [ ] `(cd oe_studio && npm test)` passes (100 %)
- [ ] `idf.py -DOE_BOARD=<id> build` succeeds with no new warnings
- [ ] New behavior is covered by a regression test that fails without the change
- [ ] Every frame stays within the board's `frame_budget_us` and idle draws 0 frames (hardware numbers above, or "no board")
- [ ] `CHANGELOG.md` `[Unreleased]` updated (or `skip-changelog` label: docs/CI/tests only)
- [ ] Docs updated (`docs/STATE_MACHINES.md` and/or `boards/<id>/COOKBOOK.md` if applicable)
- [ ] No LVGL / `Arduino_GFX` / vendor BSP code or dependencies added
