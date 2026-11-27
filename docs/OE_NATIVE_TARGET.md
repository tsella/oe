# `oe-studio` Native Target — Plan

> Owner decision (2026-11-26): `oe-studio generate` supports two targets, **native `oe_ui`** and **LVGL 9 (`oe_lvgl_compat`)**, and **native is the default**. Baseline: `v0.6.0`.

## 0. Why

The generator emits LVGL 9 calls today (Phase 3 §1.3). That made the output portable to real LVGL and reused the shim's subjects, translations, timelines, screen loads and composites. It also costs:

| Cost of the LVGL target | Native target |
| :--- | :--- |
| `oe_lvgl_compat` linked (≈ 20 KB with the extensions the output needs) | Only `oe_ui` (and the widget files it uses) |
| A 48-slot observer pool, coalesced per frame | Bindings compiled to direct update calls: no pool, no per-frame queue |
| One bound `oe_ui` context per firmware, so a generated app must share the context of any hand-written LVGL screens (the showcase's XML APP lives inside the ui-kit) | Each generated app owns its `oe_ui_ctx_t`, so it can be a demo of its own |
| LVGL event / style indirection per call | Direct `oe_ui_*` calls and style fields |

The LVGL target stays for projects that build against real LVGL or mix generated screens with LVGL code.

## 1. Selecting the Target

* `<oe-project target="native|lvgl">`, overridable with `oe-studio generate --target`. The default is `native`.
* Both targets generate the same public API shape: `<name>_init(ctx)`, page enum, `<name>_go/back/current`, `<name>_play_/stop_<motion>`, `<name>_show_/close_<box>`, and state accessors `<name>_set_<var>()` / `<name>_get_<var>()` (the LVGL target keeps its `lv_subject_t` struct too).
* The preview, checks, studio and MCP work with both targets through the `oe_studio_app` hooks (set / get var, current page, step), so the runner no longer assumes `lv_timer_handler`.

## 2. Native Runtime (generated, per project)

| Feature | Native implementation |
| :--- | :--- |
| State vars | A generated struct of values; `<name>_set_<var>()` stores, then calls the generated update functions of every binding that reads it (known at generation time). Safe from other tasks via a small lock-free set queue drained in the frame hook. |
| Two-way links | `oe_ui_set_event_cb` on VALUE_CHANGED writes the var. |
| Looks | Style fields set directly. State looks (`.pressed`, `.checked`, `.disabled`) are applied by generated handlers on PRESSED / RELEASED / state changes (oe_ui's `on_state_change` hook), restoring the base values. |
| Translations | Generated string tables per language; `<name>_set_language()` re-sets tagged labels and cells. RTL labels follow `oe_ui`'s BiDi. |
| Motions | `oe_ui_anim_start_ex` steps (timeline offsets as delays). |
| Navigation | `oe_ui_screen_load_anim` with the app's back surface. |
| Lists, message boxes, menus, tabviews | Built from `oe_ui` primitives in a small shared component (`oe_ui_compose`: list rows on a scroll, modal box, tileview pages with a tab bar, menu pages with a header and back button), so the native output needs no LVGL shim. |
| Images | `oe_ui_img_dsc_t` descriptors (the same C arrays). |

## 3. Milestones

| # | Milestone | Done when |
| :-: | :--- | :--- |
| N1 | Target switch, shared API shape, runner hooks for both targets | LVGL output unchanged (goldens identical); `target` validated |
| N2 | Native core: widgets, geometry, looks incl. state looks, events, navigation, motions | Watch example native: checks pass with the same goldens |
| N3 | Native state store and bindings (incl. cross-task sets), translations | Host test like T102 for the native build; 0-frame idle |
| N4 | `oe_ui_compose`: list, message box, menu, tabview natively | Fitness example native: checks pass |
| N5 | Board: the XML app as its own carousel demo on its own context; frame-time parity; footprint comparison of both targets | `b` sweep 0 slow; docs; release |

Goldens are shared between targets: the same XML must render the same pixels either way (a native-vs-LVGL pixel diff over every example page is part of the S-suite).
