# `oe` XML Dialect v1 — Reference

`oe` XML describes `oe` screens: pages, widgets, shared looks, state variables with bindings, events and navigation, motions and translations. The `oe-studio` toolchain ([`oe_studio/`](../oe_studio/)) checks it and turns it into C — direct `oe_ui` C by default (`target="native"`), or plain LVGL 9 C (`target="lvgl"` / `--target lvgl`). The device needs no XML parser and pays no RAM for it (an optional streaming runtime loader `oe_xml_rt` is available behind `CONFIG_OE_XML_RUNTIME`). The format is `optimi_embedded`'s own XML dialect and does not read or write third-party XML formats.

```bash
node oe_studio/bin/oe-studio.js validate examples/oe_xml/watch/watch.xml
```

Diagnostics look like compiler messages (`file:line:col: error: … [code]`), and the exit status is 1 when there are errors. Section 10 is generated from the schema the validator uses, so it is always exact.

```bash
node oe_studio/bin/oe-studio.js generate examples/oe_xml/watch/watch.xml                 # → examples/oe_xml/watch/gen/ (default: native oe_ui)
node oe_studio/bin/oe-studio.js generate examples/oe_xml/watch/watch.xml --target lvgl   # → plain LVGL 9 C
```

---

## 1. File Layout

```xml
<?xml version="1.0" encoding="UTF-8"?>
<oe-project name="watch" version="1" start="home">
  <panel w="466" h="466" shape="round"/>
  <theme> <value/> <look/> <state-var/> <asset/> </theme>
  <strings langs="en he"> <s/> </strings>
  <motion name="intro"> <step/> </motion>
  <part-def name="nav_button"> <input/> <build base="button"/> </part-def>
  <page name="home" keep="true"> widgets, <on/> </page>
</oe-project>
```

* Files are UTF-8 XML 1.0. DOCTYPE, external entities and processing instructions are refused. Comments are kept when the studio saves.
* Names (`name`, `id`) are C identifiers: the generated C uses them (`ui_<id>`, `<page>_create()`). C keywords are refused.
* `version` counts saves. The studio increments it and refuses a save made from an older version.
* `<panel board="…" w h shape>` sets the screen the project targets. `oe-studio` knows several boards (`GET /api/boards`); `board` must agree with `w`, `h` and `shape`. Sizes are even, 64–800 px.
* `start` names the first page (default: the first `<page>`). The start page always exists. Other pages are created when visited and deleted when left, unless `keep="true"`.

## 2. Values, Looks and Units

* **Literals**: integers (`12`, `-4`), pixels, `N%` of the parent (sizes only), `#RGB` / `#RRGGBB` colours, `0–255` or `N%` opacity, `true` / `false`.
* **`$name`** refers to a `<value name type v>` in `<theme>`, a project-wide constant (write `$$` at the start of a `string` or `text` attribute for a literal leading `$`). Types must match: a colour value only goes where a colour is expected. Inside a `<part-def>`, `$name` can also be one of the part's inputs.
* **Geometry**: `x` / `y` are pixel offsets from `align` (default `top-left`) or `center`. `x="center"` alone centres horizontally, and `x="center" y="center"` centres both ways. `w` / `h` are pixels, `N%` of the parent, or `content`; `content` leaves the size unset so the widget sizes itself, as labels do. Positions take no `%`, because LVGL positions are pixels. Use `align` for edges.
* **Flex**: containers (`box`, `button`, `page`, `tab`, `tile`) take `flow="row|column"`, `main`, `cross` and `gap`; children are then laid out and their `x` / `y` are ignored.

### Looks

A look property is an attribute named `[part.]property[.state]`:

```xml
<look name="pill" radius="28" bg="$card" bg.pressed="$accent" text-color.pressed="#000"/>
<slider indicator.bg="$accent" knob.bg.pressed="#fff"/>
<buttonmatrix items.bg="#222" items.bg.checked="$accent"/>
```

Named `<look>`s become shared `lv_style_t`s, applied with `look="a b"` in order. Properties written on a widget apply to that widget only (`lv_obj_set_style_*`). A few properties (image tint and opacity, `line-space`) have no shared LVGL style setter. They are allowed on widgets but not in `<look>`. Dots rather than `@` or `:` keep every file valid, namespace-clean XML, so browsers, VS Code and `xmllint` read it as is.

## 3. State Variables and Bindings

```xml
<state-var name="volume" type="int" v="40" min="0" max="100"/>
<slider link="volume"/>                                <!-- two-way: dragging sets volume -->
<label text="{fmt('%d%%', volume)}"/>                  <!-- re-rendered when volume changes -->
<label show-if="{volume > 0}" text="{volume > 80 ? 'Loud' : 'OK'}"/>
```

* Types: `int` (with optional `min` / `max`), `float`, `bool`, `string` (≤ 63 bytes) and `color` (`#RRGGBB`). They compile to LVGL 9 subjects (`lv_subject_t`), so other code can read and set them, from any task with the `_async` setters.
* `link="var"` binds a widget's value both ways: `slider`, `arc`, `bar` (one way), `dropdown`, `roller` and `spinbox` take int vars; `switch` and `checkbox` take bool or int.
* Look properties written on a widget accept `{expressions}` too: colours (`bg="{accent}"`, `border-color="{busy ? #E0902C : accent}"`), opacities and pixel sizes (`border="{level / 10}"`). Shared `<look>`s and flavors are fixed.
* Attributes typed `num`, `cond` or `text` accept `{expressions}`. The generator turns each into an observer that re-applies the attribute when a variable it reads changes. Nothing is polled, so idle stays at 0 frames.

## 4. Expressions

| Kind | Syntax |
| :--- | :--- |
| Literals | `12`, `-3`, `1.5`, `'text'`, `"text"`, `true`, `false`, `#RGB`, `#RRGGBB` |
| Variables | state-var names |
| Arithmetic | `+ - * / %` (ints stay ints; `/` truncates like C) |
| Text | `a . b` joins (numbers become text) |
| Compare / logic | `== != < <= > >=`, `&& || !` |
| Choice | `c ? a : b` |
| Functions | `fmt('pattern', …)` (`%d %i %u %x %X %s %f`, flags / width / precision), `abs(x)`, `min(a, b)`, `max(a, b)` |

Colours support `== != ?:` only. Expressions are type-checked. `'x' + 1` is an error (join text with `.`). So is a `fmt()` whose placeholders don't match its values, or an unknown variable. Expressions that read no variable are folded when the C is generated.

## 5. Events and Navigation

```xml
<button text="Next">
  <on tap="inc:count; go:details move-left 300"/>
  <on long="call:on_reset"/>
</button>
<page name="home"><on load="play:intro"/> …</page>
```

| Event | LVGL event | Action | Effect |
| :--- | :--- | :--- | :--- |
| `tap` | `CLICKED` | `call:fn` | calls `void fn(lv_event_t *e)`, a stub generated once in `<project>_events.c` |
| `press` / `release` | `PRESSED` / `RELEASED` | `go:page [anim] [ms]` | `lv_screen_load_anim` to the page (anim default `none`; 300 ms when an anim is given) |
| `long` | `LONG_PRESSED` | `back` | returns to the previous page with the reverse animation |
| `change` | `VALUE_CHANGED` | `set:var=expr` | sets a state var to an expression of its type |
| `load` / `unload` | `SCREEN_LOADED` / `UNLOADED` (pages) | `inc:var[=n]` / `dec:var[=n]` / `toggle:var` | steps or flips a var |
| | | `play:motion` / `stop:motion` | starts or stops a motion |
| | | `show:box` / `close:box` | opens or closes a `<msgbox>` (§8b) |
| | | `lang:code` | switches the UI language |

Actions run left to right, separated by `;`.

## 6. Motions

```xml
<motion name="intro" repeat="1">
  <step target="title" prop="y" from="20" to="70" ms="450" ease="overshoot"/>
  <step target="vol" prop="value" from="0" to="40" ms="600" delay="150" ease="bezier(.2,.8,.2,1)"/>
</motion>
```

A motion is an `lv_anim_timeline_t` of up to 8 steps: `x`, `y`, `w`, `h` on any widget, and `value` on sliders, arcs and bars. `repeat` is a count or `forever`, and `reverse="true"` plays it backwards. A project has at most 4 motions, the `CONFIG_OE_LVGL_TIMELINE_MAX` default.

## 7. Parts (Reusable Components)

```xml
<part-def name="nav_button">
  <input name="label" type="string" default="Go"/>
  <build base="button" w="180" h="56" look="pill" text="$label"/>
</part-def>
<use part="nav_button" x="center" y="360" label="Settings"><on tap="go:settings"/></use>
```

A part becomes `oe_ui_obj_t *<project>_part_<name>_create(oe_ui_obj_t *parent, …)` on the default `native` target (e.g. `watch_part_nav_button_create(parent, label)`), or `lv_obj_t *<project>_part_<name>_create(lv_obj_t *parent, …)` on `target="lvgl"`. `<use>` takes the common geometry attributes, one attribute per input, and `<on>` events. Ids inside a part are local to it. Parts cannot use themselves or form mutual recursion cycles.

**Slots and flavors.** A `<hole/>` inside a container of the build is where the children of a `<use>` go, and `<project>_part_<name>_create` gains a `**hole` out-parameter (`oe_ui_obj_t **hole` on `native`, `lv_obj_t **hole` on `lvgl`). A `<flavor name>` holds look properties that `<use flavor="…">` applies to the instance:

```xml
<part-def name="panel">
  <input name="title" type="string"/>
  <flavor name="warm" border="2" border-color="#E0902C"/>
  <build base="box" w="300" h="120" flow="column">
    <label text="$title"/>
    <box w="270" h="56" flow="row"><hole/></box>
  </build>
</part-def>
<use part="panel" title="Accent" flavor="warm"><button text="Cyan"/><button text="Amber"/></use>
```

## 7b. Includes

`<include file="../shared/theme.xml"/>` merges another file's `<theme>`, `<strings>`, `<motion>`, `<part-def>` and `<msgbox>` elements. That file's root is `<oe-include>`, and it may include further files, up to four levels deep, with no cycles. Paths are relative and must stay inside the workspace (in the studio), else inside the working folder when it contains the project, else inside the project's repository (the nearest folder with `.git`), else inside the project's folder. Strings blocks merge when they list the same languages. Diagnostics name the included file, and the preview does not map its elements to screen rectangles.

## 8. Translations

```xml
<strings langs="en he">
  <s id="volume" en="Volume" he="עוצמה"/>
</strings>
<label text="@volume"/>      <!-- @id is a string; write @@ for a literal leading @ -->
```

Table cells take `@id` too and follow language changes. Message-box titles and text follow them; message-box button text is resolved when the box opens.

## 8b. Charts, Menus and Message Boxes

```xml
<chart min="40" max="180"><series color="#E0902C" values="70,72,75" push="{hr}"/></chart>

<menu root="main">
  <menu-page id="main" title="Settings">
    <menu-section>
      <menu-item text="Haptics"><switch link="haptics"/></menu-item>
      <menu-item text="Zones" page="zones"/>
    </menu-section>
    <menu-separator/>
    <menu-item text="Reset"><on tap="show:reset"/></menu-item>
  </menu-page>
  <menu-page id="zones" title="Zones"> … </menu-page>
</menu>

<msgbox name="reset" title="Reset today?" text="@reset_hint">       <!-- top level, like <motion> -->
  <msgbox-button id="ok" text="@ok"><on tap="set:hr=72; close:reset"/></msgbox-button>
</msgbox>
```

* **Charts** draw one line. `values` are the first points, and every new value of `push` adds one. A second `<series>` is an error, because the `oe_ui` chart has a single line.
* **Menus** show one page at a time, with a header and a back button. `page` on an item opens that page; items can hold widgets and `<on>` actions. `root-back="true"` shows a back button on the first page too.
* **Message boxes** are modal over the current page. `show:name` opens one, `close:name` closes it, and changing page closes any that are open. Each becomes `<name>_show_<box>()` / `<name>_close_<box>()` in the generated header. At most 4 buttons.

Strings compile to an LVGL translation pack, and `@id` labels are tagged so that `lang:he` (or `lv_translation_set_language`) switches them, right-to-left included. A missing translation is a warning, and the label shows the id.

## 9. Generated C

`oe-studio generate <project.xml> [--out dir] [--target native|lvgl]` writes three files (default `gen/` next to the project, using `<oe-project target="…">` which defaults to `native`):

| File | Contents |
| :--- | :--- |
| `<name>_gen.h` | Page enum `<NAME>_PAGE_*`, `<name>_ui` (one object pointer per id), state accessors (`<name>_get_<var>()` / `<name>_set_<var>()` / `<name>_set_<var>_async()` on `native`; `<name>_vars` `lv_subject_t` struct on `lvgl`), and `<name>_init()`, `<name>_page()`, `<name>_go()`, `<name>_back()`, `<name>_current()`, `<name>_play_<motion>()` / `_stop_<motion>()`, `<name>_show_<box>()` / `_close_<box>()`, `<name>_part_<part>_create()` |
| `<name>_gen.c` | Looks/cascades, translations, images, bindings/observers, event dispatchers, page builders and navigation. Always regenerated: do not edit |
| `<name>_events.c` | One stub per `call:` callback. Written once; later runs only append stubs for new callbacks |

Default `native` target (`oe_ui` directly, no LVGL shim):

```c
#include "watch_gen.h"
watch_init(&ctx, &front, &back);                  // state, hooks, kept pages, start page
watch_set_batt_async(64);                         // from another task: drained on next frame
for (;;) { watch_frame(&touch, now_us); }
```

With `--target lvgl` (or `<oe-project target="lvgl">`, plain LVGL 9 C for `oe_lvgl_compat` or upstream LVGL 9):

```c
#include "watch_gen.h"
oe_lvgl_bind_display(&front, &back);              // back surface: animated go: loads
watch_init();                                     // vars, styles, kept pages, start page
lv_subject_set_int_async(&watch_vars.batt, 64);   // from another task: bound widgets follow
for (;;) { lv_tick_inc(16); lv_timer_handler(); }
```

* Both targets build cleanly as C99 / C11 (`-Wall -Wextra -Werror`) and their headers can be included from C++20. Output is deterministic: the same XML gives the same bytes.
* `<name>_ui.<id>` is `NULL` while its page does not exist. Pages without `keep` are created when visited and deleted after the screen load that leaves them; their handles, observers and motions go with them.
* Every object gets one event dispatcher (`LV_EVENT_ALL`), so the base shim's single callback slot is enough. Every `{expression}` gets one observer per variable it reads; each `link` uses one more. The generator prints the total. The shim's pool holds `CONFIG_OE_LVGL_MAX_OBSERVERS` (48).
* Images: opaque PNGs become `LV_COLOR_FORMAT_RGB565_SWAPPED` (the panel's byte order, drawn without a swap); PNGs with alpha become `LV_COLOR_FORMAT_RGB565A8`.
* Integer `/` and `%` by zero give 0, and `+ - *` are computed in 64 bits and truncated to 32, so no expression has undefined behaviour in C.

### Preview

```bash
node oe_studio/bin/oe-studio.js preview examples/oe_xml/watch/watch.xml --page settings --lang he --set dnd=1 --out s.png --rects s.json
```

`preview` builds the real `oe_ui`, `oe_gfx` and `oe_lvgl_compat` sources with the generated C for the host (`clang` / `clang++`, or `$CC` / `$CXX`), runs the app the way the board does (`lv_timer_handler`, front and back surfaces, `--ms` of settled frames, 1500 by default), and writes the active screen as a PNG with the round panel's corners transparent. What it shows is what the board draws, pixel for pixel. `--rects` lists every object's screen rectangle with the `line:col` of the XML element that made it (the generated code tags objects only in preview builds; in firmware the tag is `(void)`). Every preview also reports object-pool use against the showcase's 256 and warns when the pool is full, because `oe_ui` then leaves widgets out without an error. The runtime compiles once per source change (≈ 3 s, cached in `$TMPDIR/oe-studio-<uid>`); after that a preview takes about 0.2 s.

## 10. Schema Reference (generated)

Generated by `oe-studio schema --markdown`; a test fails when this section and the schema disagree. `*` marks required attributes.

<!-- schema:begin -->
### Common widget attributes

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `id` | `ident` |  | Name; the generated C exposes it as ui_<id> |
| `x` | `pos` |  | X: px or center |
| `y` | `pos` |  | Y: px or center |
| `w` | `size` |  | Width: px, N% or content |
| `h` | `size` |  | Height: px, N% or content |
| `align` | `top-left` \| `top-mid` \| `top-right` \| `left-mid` \| `center` \| `right-mid` \| `bottom-left` \| `bottom-mid` \| `bottom-right` |  | Anchor in the parent; x / y offset from it |
| `look` | `look` |  | Named looks (space-separated), applied in order |
| `fade` | `fade` |  | Named `<fade>` gradient background from `<theme>` |
| `hidden` | `bool` |  | Start hidden |
| `show-if` | `cond` |  | Visible while the expression is true |
| `checked-if` | `cond` |  | Checked state while the expression is true |
| `disabled-if` | `cond` |  | Disabled state while the expression is true |
| `clickable` | `bool` |  | Receives taps |
| `scrollable` | `bool` |  | Scrolls its children |
| `checkable` | `bool` |  | Toggles the checked state on tap |

### Look properties

Usable on any widget, page or container sub-element, and in `<look>` (except where noted). Prefix a part and suffix a state: `items.bg.checked`.

Parts: `main`, `indicator`, `knob`, `items`, `selected`. States: `pressed`, `checked`, `disabled`, `focused`.

| Property | Type | In `<look>` | Meaning |
| :--- | :--- | :-: | :--- |
| `bg` | `color` | yes | Background colour |
| `bg-opa` | `opa` | yes | Background opacity |
| `bg-grad` | `color` | yes | Gradient end colour (needs grad-dir) |
| `grad-dir` | `none` \| `ver` \| `hor` \| `linear` \| `radial` \| `conical` | yes | Gradient direction |
| `main-stop` | `uint` | yes | Gradient start stop (0–255) |
| `grad-stop` | `uint` | yes | Gradient end stop (0–255) |
| `border` | `px` | yes | Border width |
| `border-color` | `color` | yes | Border colour |
| `radius` | `px` | yes | Corner radius |
| `pad` | `px` | yes | Padding on all sides |
| `pad-row` | `px` | yes | Gap between rows |
| `pad-col` | `px` | yes | Gap between columns |
| `text-color` | `color` | yes | Text colour |
| `text-align` | `auto` \| `left` \| `center` \| `right` | yes | Text alignment |
| `font` | `12` \| `14` \| `16` \| `18` \| `20` \| `24` \| `26` \| `28` \| `44` \| `48` | yes | Font size (px) |
| `line-space` | `px` | no | Extra space between text lines |
| `line-width` | `px` | yes | Line width |
| `line-color` | `color` | yes | Line colour |
| `line-rounded` | `bool` | yes | Round line ends |
| `arc-width` | `px` | yes | Arc width |
| `arc-color` | `color` | yes | Arc colour |
| `arc-rounded` | `bool` | yes | Round arc ends |
| `image-recolor` | `color` | no | Image tint colour |
| `image-recolor-opa` | `opa` | no | Image tint strength |
| `image-opa` | `opa` | no | Image opacity |
| `length` | `px` | yes | Tick length (scales) |

### Widgets

#### `<box>`: Container (card, row, column)

LVGL: `lv_obj_create` · takes widget children

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `flow` | `row` \| `column` \| `none` |  | Flex layout of the children |
| `main` | `start` \| `center` \| `end` \| `between` \| `around` \| `evenly` |  | Main-axis alignment |
| `cross` | `start` \| `center` \| `end` |  | Cross-axis alignment |
| `gap` | `px` |  | Gap between children |

#### `<label>`: Text

LVGL: `lv_label_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `text` | `text` |  | Text, @string or {expr} |

#### `<symbol>`: Phosphor Fill icon (75 OE / 62 LV)

LVGL: `lv_label_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `home` \| `bars` \| `list` \| `ok` \| `close` \| `plus` \| `minus` \| `up` \| `down` \| `left` \| `right` \| `refresh` \| `eye-open` \| `eye-close` \| `bullet` \| `audio` \| `video` \| `play` \| `pause` \| `stop` \| `prev` \| `next` \| `eject` \| `shuffle` \| `loop` \| `mute` \| `volume-mid` \| `volume-max` \| `power` \| `charge` \| `batt-full` \| `batt-3` \| `batt-2` \| `batt-1` \| `batt-empty` \| `wifi` \| `bluetooth` \| `usb` \| `gps` \| `bell` \| `file` \| `directory` \| `image` \| `drive` \| `sd-card` \| `save` \| `download` \| `upload` \| `edit` \| `cut` \| `copy` \| `paste` \| `trash` \| `backspace` \| `new-line` \| `keyboard` \| `settings` \| `warning` \| `tint` \| `dummy` \| `mic` \| `lock` \| `thermo` \| `sun` \| `moon` \| `call` \| `envelope` \| `heart` \| `comment` \| `share` \| `user` \| `sparkles` \| `robot` \| `terminal` \| `clock` | `wifi` | Symbol name (see docs/Symbol_Contact_Sheet.png) |

#### `<button>`: Button (text makes a centred label)

LVGL: `lv_button_create` · takes widget children

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `text` | `text` |  | Label text |
| `flow` | `row` \| `column` \| `none` |  | Flex layout of the children |
| `main` | `start` \| `center` \| `end` \| `between` \| `around` \| `evenly` |  | Main-axis alignment |
| `cross` | `start` \| `center` \| `end` |  | Cross-axis alignment |
| `gap` | `px` |  | Gap between children |

#### `<switch>`: On / off switch

LVGL: `lv_switch_create` · `link`: bool or int state var

#### `<checkbox>`: Checkbox with text

LVGL: `lv_checkbox_create` · `link`: bool or int state var

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `text` | `string` |  | Text |

#### `<slider>`: Horizontal slider

LVGL: `lv_slider_create` · `link`: int state var

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `min` | `int` | `0` | Minimum |
| `max` | `int` | `100` | Maximum |
| `value` | `num` |  | Value (or an expression) |

#### `<arc>`: Arc dial

LVGL: `lv_arc_create` · `link`: int state var

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `min` | `int` | `0` | Minimum |
| `max` | `int` | `100` | Maximum |
| `value` | `num` |  | Value (or an expression) |
| `bg-start` | `int` |  | Background start angle |
| `bg-end` | `int` |  | Background end angle |

#### `<bar>`: Progress bar

LVGL: `lv_bar_create` · `link`: int state var

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `min` | `int` | `0` | Minimum |
| `max` | `int` | `100` | Maximum |
| `value` | `num` |  | Value (or an expression) |

#### `<dropdown>`: Drop-down list

LVGL: `lv_dropdown_create` · `link`: int state var

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `options` | `options` |  | Options, A\|B\|C |
| `selected` | `num` |  | Selected index |

#### `<textarea>`: Text input

LVGL: `lv_textarea_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `text` | `string` |  |  |
| `placeholder` | `string` |  |  |
| `one-line` | `bool` |  |  |
| `password` | `bool` |  |  |

#### `<keyboard>`: On-screen keyboard

LVGL: `lv_keyboard_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `target` | `ref:textarea` |  | Text input it types into |

#### `<chart>`: Line chart (one series)

LVGL: `lv_chart_create` · children: `<series>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `min` | `int` | `0` |  |
| `max` | `int` | `100` |  |

#### `<menu>`: Drill-down menu: pages of items with a back button

LVGL: `lv_menu_create` · children: `<menu-page>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `root` * | `ref:menu-page` |  | First page |
| `root-back` | `bool` |  | Back button on the first page too |

#### `<spinner>`: Busy indicator

LVGL: `lv_spinner_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `ms` | `uint` | `1000` | Turn time |
| `sweep` | `uint` | `60` | Arc length (degrees) |

#### `<led>`: Indicator light

LVGL: `lv_led_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `color` | `color` |  |  |
| `brightness` | `num` |  | 0–255 |
| `on` | `cond` |  |  |

#### `<line>`: Polyline

LVGL: `lv_line_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `points` | `points` |  | 'x,y x,y …' |

#### `<image>`: Image

LVGL: `lv_image_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `src` | `asset` |  |  |
| `scale` | `num` |  | 256 = 1× |
| `rotation` | `num` |  | 0.1° units |
| `pivot-x` | `int` |  |  |
| `pivot-y` | `int` |  |  |

#### `<imagebutton>`: Image button

LVGL: `lv_imagebutton_create`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `src` | `asset` |  | Released image |
| `src-pressed` | `asset` |  | Pressed image |

#### `<scale>`: Round or linear scale with needles

LVGL: `lv_scale_create` · children: `<section>`, `<needle>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `mode` | `round-inner` \| `round-outer` \| `horizontal-top` \| `horizontal-bottom` \| `vertical-left` \| `vertical-right` | `round-inner` |  |
| `min` | `int` | `0` |  |
| `max` | `int` | `100` |  |
| `ticks` | `uint` |  | Total tick count |
| `major-every` | `uint` |  |  |
| `labels` | `bool` |  |  |
| `angle-range` | `uint` |  |  |
| `rotation` | `num` |  | Rotation (degrees) |

#### `<roller>`: Option roller

LVGL: `lv_roller_create` · `link`: int state var

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `options` | `options` |  |  |
| `selected` | `num` |  |  |
| `rows` | `uint` |  | Visible rows |
| `infinite` | `bool` |  |  |

#### `<list>`: List of text and button rows

LVGL: `lv_list_create` · children: `<list-text>`, `<list-button>`

#### `<tileview>`: Swipeable full-size tiles

LVGL: `lv_tileview_create` · children: `<tile>`

#### `<tabview>`: Tab bar and swipeable pages

LVGL: `lv_tabview_create` · children: `<tab>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `bar` | `top` \| `bottom` | `top` |  |
| `bar-size` | `px` |  |  |

#### `<buttonmatrix>`: Grid of buttons in one object

LVGL: `lv_buttonmatrix_create` · children: `<row>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `one-checked` | `bool` |  |  |

#### `<spinbox>`: Numeric spinbox

LVGL: `lv_spinbox_create` · `link`: int state var

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `digits` | `uint` | `4` |  |
| `dec-at` | `uint` | `0` | Digits before the decimal point (0 = none) |
| `min` | `int` | `-9999` |  |
| `max` | `int` | `9999` |  |
| `step` | `uint` | `1` |  |
| `value` | `num` |  |  |
| `rollover` | `bool` |  |  |

#### `<table>`: Table

LVGL: `lv_table_create` · children: `<cell>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `cols` | `list` |  | Column widths, e.g. 120,80 |

### Sub-elements

#### `<on>` (in any widget or page)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `tap` | `actions` |  |  |
| `press` | `actions` |  |  |
| `release` | `actions` |  |  |
| `long` | `actions` |  |  |
| `change` | `actions` |  |  |
| `load` | `actions` |  |  |
| `unload` | `actions` |  |  |

#### `<section>` (in `<scale>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `from` * | `int` |  |  |
| `to` * | `int` |  |  |
| `color` | `color` |  |  |
| `width` | `px` |  |  |

#### `<needle>` (in `<scale>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `id` | `ident` |  |  |
| `value` * | `num` |  |  |
| `length` | `int` | `80` |  |
| `color` | `color` |  |  |
| `width` | `px` |  |  |

#### `<list-text>` (in `<list>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `text` * | `string` |  |  |

#### `<list-button>` (in `<list>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `id` | `ident` |  |  |
| `text` * | `string` |  |  |

#### `<series>` (in `<chart>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `color` | `color` |  |  |
| `values` | `list` |  | Initial points, oldest first |
| `push` | `num` |  | Each new value of this expression is added as a point |

#### `<menu-page>` (in `<menu>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `id` * | `ident` |  |  |
| `title` | `string` |  |  |

#### `<menu-section>` (in `<menu-page>`)

#### `<menu-item>` (in `<menu-page>`, `<menu-section>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `id` | `ident` |  |  |
| `text` | `text` |  |  |
| `page` | `ref:menu-page` |  | Page this item opens |

#### `<menu-separator>` (in `<menu-page>`, `<menu-section>`)

#### `<tile>` (in `<tileview>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `col` * | `uint` |  |  |
| `row` * | `uint` |  |  |
| `dir` | `all` \| `hor` \| `ver` \| `left` \| `right` \| `top` \| `bottom` \| `none` | `all` |  |
| `flow` | `row` \| `column` \| `none` |  | Flex layout of the children |
| `main` | `start` \| `center` \| `end` \| `between` \| `around` \| `evenly` |  | Main-axis alignment |
| `cross` | `start` \| `center` \| `end` |  | Cross-axis alignment |
| `gap` | `px` |  | Gap between children |

#### `<tab>` (in `<tabview>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `title` * | `string` |  |  |
| `flow` | `row` \| `column` \| `none` |  | Flex layout of the children |
| `main` | `start` \| `center` \| `end` \| `between` \| `around` \| `evenly` |  | Main-axis alignment |
| `cross` | `start` \| `center` \| `end` |  | Cross-axis alignment |
| `gap` | `px` |  | Gap between children |

#### `<row>` (in `<buttonmatrix>`)

#### `<key>` (in `<row>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `text` * | `string` |  |  |
| `w` | `uint` |  | Width units (1–15) |
| `ctrl` | flags: `hidden` `disabled` `checkable` `checked` `click-trig` `no-repeat` |  |  |

#### `<cell>` (in `<table>`)

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `r` * | `uint` |  |  |
| `c` * | `uint` |  |  |
| `text` * | `text` |  | Text, @string (follows the language) or {expr} |
| `merge` | `bool` |  | Merge with the cell to the right |

### Project elements

#### `<oe-project>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `target` | `native` \| `lvgl` |  | Generated code: native oe_ui calls, or LVGL 9 calls through oe_lvgl_compat |
| `name` * | `ident` |  |  |
| `version` | `uint` |  |  |
| `studio-version` | `string` |  | oe-studio version that saved this file (semver, for compatibility checks) |
| `author` | `string` |  | Developer identity who created this project |
| `updated-by` | `string` |  | Developer identity who last saved this file |
| `updated-at` | `string` |  | ISO-8601 timestamp of the last save |
| `start` | `ident` |  | First page (default: the first `<page>`) |
| `xmlns` | `string` |  |  |

#### `<panel>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `board` | `string` |  | Board id (oe-studio boards); w / h / shape must match it |
| `w` | `uint` | `466` |  |
| `h` | `uint` | `466` |  |
| `shape` | `round` \| `rect` | `round` |  |

#### `<theme>`

#### `<value>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |
| `type` * | `color` \| `int` \| `string` |  |  |
| `v` * | `string` |  |  |

#### `<look>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |

#### `<fade>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |
| `dir` | `ver` \| `hor` | `ver` | Gradient direction |
| `from` * | `color` |  | Start colour |
| `to` * | `color` |  | End colour |

#### `<state-var>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |
| `type` * | `int` \| `float` \| `string` \| `bool` \| `color` |  |  |
| `v` | `string` |  |  |
| `min` | `int` |  |  |
| `max` | `int` |  |  |

#### `<asset>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |
| `kind` | `image` | `image` |  |
| `file` * | `string` |  |  |

#### `<strings>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `langs` * | `string` |  |  |

#### `<s>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `id` * | `string` |  |  |

#### `<motion>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |
| `repeat` | `string` |  | Count or forever |
| `reverse` | `bool` |  |  |

#### `<step>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `target` * | `ref:*` |  |  |
| `prop` * | `x` \| `y` \| `w` \| `h` \| `value` |  |  |
| `from` * | `int` |  |  |
| `to` * | `int` |  |  |
| `ms` * | `uint` |  |  |
| `delay` | `uint` |  |  |
| `ease` | `ease` |  |  |

#### `<page>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |
| `keep` | `bool` |  | Created at start and kept (otherwise created on each visit) |
| `fade` | `fade` |  | Named `<fade>` gradient background from `<theme>` |
| `flow` | `row` \| `column` \| `none` |  | Flex layout of the children |
| `main` | `start` \| `center` \| `end` \| `between` \| `around` \| `evenly` |  | Main-axis alignment |
| `cross` | `start` \| `center` \| `end` |  | Cross-axis alignment |
| `gap` | `px` |  | Gap between children |

#### `<part-def>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |

#### `<flavor>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |

#### `<hole>`

#### `<msgbox>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |
| `title` | `text` |  |  |
| `text` | `text` |  |  |

#### `<msgbox-button>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `id` | `ident` |  |  |
| `text` * | `text` |  |  |

#### `<include>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `file` * | `string` |  |  |

#### `<input>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `name` * | `ident` |  |  |
| `type` * | `int` \| `string` \| `color` \| `bool` |  |  |
| `default` | `string` |  |  |

#### `<build>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `base` * | `string` |  |  |

#### `<use>`

| Attribute | Type | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `part` * | `ident` |  |  |
| `flavor` | `ident` |  | A `<flavor>` of the part |

### Events, screen animations and easings

Events: `tap` (LV_EVENT_CLICKED), `press` (LV_EVENT_PRESSED), `release` (LV_EVENT_RELEASED), `long` (LV_EVENT_LONG_PRESSED), `change` (LV_EVENT_VALUE_CHANGED), `load` (LV_EVENT_SCREEN_LOADED), `unload` (LV_EVENT_SCREEN_UNLOADED).

Screen animations (`go:page <anim> <ms>`): `none`, `move-left`, `move-right`, `move-top`, `move-bottom`, `over-left`, `over-right`, `over-top`, `over-bottom`, `out-left`, `out-right`, `out-top`, `out-bottom`, `fade-in`, `fade-out`.

Easings: `linear`, `ease-in`, `ease-out`, `ease-in-out`, `overshoot`, `bounce`, `step`, `bezier(x1,y1,x2,y2)`.
<!-- schema:end -->
