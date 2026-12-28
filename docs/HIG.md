# EvoShell Human Interface Guidelines (HIG)

Design system and component rules for all native Blood interfaces across **EvoShell** (`bar/`, `overlays/`, `lock/`, `theme/`, `evotui/`, `evopanel/`, `evogit/`, `evodash/`, `evoplayer/`, `evotop/tui/`) and companion overlays (`evosnap`).

---

## 1. Core Principles

1. **Restraint over chrome** — Every line, border, badge, and button must earn its pixels. Prefer clean hierarchy and whitespace over decorative backgrounds, icons, or redundant headers.
2. **Content-fitted geometry** — Floating popouts and TUI panels size tightly to their content. Never pad panels with dead vertical space or fixed oversized heights.
3. **One grammar across GPU and TUI** — Whether a surface renders in `pkg/ui` (`evobar`, `evodesk`, `evosnap`) or Ghostty TUI (`evotui/`), it follows the same framing, density, status tones, and typography hierarchy.
4. **Atomic tokens only** — Never invent raw pixel sizes, font sizes, or hex colors in view code. Compose exclusively from `theme/tokens.blood` (GPU) and `evotui/` (TUI).
5. **Single live theme source** — Every surface reads `$EVOSHELL_STATE/theme.json` (fallback `$EVOSHELL_CONFIG/theme.json`) and reacts live to theme/font changes.
6. **Pure views, verified layouts** — View files perform zero I/O, process spawns, or network calls (`config/purity_tests.blood`). Every TUI view passes `tui.audit_frame` and `tui.lint_layout` across desktop and compact widths.

---

## 2. Choosing a Surface

| Surface Type | Use For | Stack |
| --- | --- | --- |
| **GPU Layer-Shell** (`evobar`, `evodesk`, `evosnap`, `evolock`) | Always-on bar, instant overlays (Runner, Clipboard, Power, OSD, Notifications, Polkit, Look), freeze-frame capture, lockscreen | `pkg/ui` + `theme/` + `charts/` (Cairo for `evolock`) |
| **Native Blood TUI** (`evopanel`, `evogit`, `evodash`, `evoplayer`, `evotop-tui`) | Hover/detachable status panels, dense lists, multi-pane dashboards, keyboards-first apps | Ghostty + `evotui/` |
| **Thin Config Export** (Brave, Ghostty, Yazi, `mpv`) | Heavyweight third-party apps | Generated from `theme.json` |

---

## 3. Typography (`theme/tokens.blood`)

Use **only** the 6 whole-`pt` tokens (at 96 DPI, `px = pt * 4 / 3`). Never use ad-hoc or fractional `pt` sizes.

| Token | Size | Role |
| --- | --- | --- |
| `TYPE_BODY` | `8pt` (`10.67px`) | Bar pills, FieldsetBox legends, badges, captions, buttons, compact metadata |
| `TYPE_SUB` | `9pt` (`12.0px`) | Secondary metadata (artist/album, clocks, KPI units, telemetry subtitles) |
| `TYPE_UI` | `11pt` (`14.67px`) | Primary desktop UI text (Runner, Clipboard, notification body, card titles) |
| `TYPE_TERM` | `13pt` (`17.33px`) | Terminal base, dashboard headers, track titles, host names, notification titles |
| `TYPE_KPI_SM` | `16pt` (`21.33px`) | Compact KPI figures |
| `TYPE_KPI` | `18pt` (`24.0px`) | Primary KPI figures & Now Playing headline |

- **Truncation**: Always truncate on Unicode scalar boundaries (`theme.truncate_utf8` or `std.text.floor_char_boundary`) with `"…"` — never slice raw UTF-8 bytes.

---

## 4. Spacing, Radii, Borders & Alphas

| Category | Canonical Tokens (`theme/tokens.blood`) |
| --- | --- |
| **Spacing** | `SPACE_1` (1), `SPACE_XXS` (2), `SPACE_3` (3), `SPACE_XS` (4), `SPACE_SM` (6), `CARD_GAP` (8), `SPACE_MD` (10), `SPACE_LG` (14) |
| **Layout rhythm** | `PANEL_PAD` (14), `SECTION_GAP` (10), `CARD_GAP` (8), `ROW_GAP` (6) |
| **Radii** | `RADIUS_HAIRLINE` (1), `RADIUS_XXS` (2), `RADIUS_XS` (3), `RADIUS_SM` (6), `RADIUS_MD` (8), `RADIUS_LG` (10), `RADIUS_PILL` (18), `RADIUS_FULL` (999) |
| **Borders** | `BORDER_THIN` (1.0), `BORDER_PANEL` (1.5), `BORDER_FOCUS` (2.0), `BORDER_DRAG` (2.5) |
| **State blends** | `ALPHA_SURFACE_SUBTLE` (0.06), `ALPHA_HOVER` (0.08), `ALPHA_HOVER_BAR` (0.12), `ALPHA_TRACK` (0.16), `ALPHA_ACTIVE` (0.22), `ALPHA_PRESSED` (0.30) |

---

## 5. Color & Semantic Tones

Never hardcode hex colors in views. Map state strictly to semantic palette roles (`theme.Palette` / `evotui` tones):

- **Surfaces**: `bg` (window), `mantle` (FieldsetBox / input interior), `divider` (1px borders & rules)
- **Ink**: `fg` (primary text), `muted` (secondary metadata, legends, inactive labels), `on_fill(col, pal)` (WCAG-checked ink on filled accent/status buttons)
- **Unified `Tone` enum** (`theme.Tone` on GPU, `evotui.Tone` on TUI, resolved via `tone_color(pal, tone)`):
  - `Fg` / `Muted` — primary and secondary text
  - `Accent` — active selection, focus border, primary CTA
  - `Green` — healthy, connected, active download, positive delta
  - `Blue` / `Cyan` / `Magenta` — informational / neutral accents
  - `Yellow` / `Orange` — queued, warning, degraded, syncing
  - `Urgent` — error, destructive action, offline/failed

---

## 6. Component Rules & Do / Don't

### Fieldset Framing (GPU `open_fieldset` / `fieldset_legend_meta`, TUI `evotui.NotchText`)
- **Do** frame logical sections with a rounded FieldsetBox, bold legend in the top-left border cutout (plus optional superscript hotkey `¹`–`⁹` in TUI).
- **Do** place concise section-level metadata in the **top-right border notch** (GPU `theme.fieldset_legend_meta(mut v, label, meta, p)`, TUI `evotui.NotchText { left, right }`) instead of spending an extra summary row inside the box.
- **Don't** nest FieldsetBoxes inside FieldsetBoxes.

### Lists & Rows
- **Do** keep resting rows borderless and transparent (no solid background fill per item). Apply hover/selection tint only via `selectable_row_style` or subtle TUI focus highlight.
- **Don't** fill entire status/queue cards (e.g. torrent rows) with colored background slabs.
- **Don't** add decorative leading arrows (`▸`) to rows unless the row is an expandable tree node or active cursor indicator.

### Multi-Line Progress Cards (e.g. Torrents, Sync Transfers)
Use a clean 3-line vertical rhythm:
1. **Title** — full width, truncated cleanly with `…`.
2. **Progress bar + status badge** — horizontal bar (`theme.progress_bar` on GPU, `evotui.solid_bar` / `evotui.draw_meter_bar` on TUI) alongside percentage and compact status badge (`Down`, `Queued`, `Error`).
3. **Stats line** — muted single line with `·`-separated telemetry (e.g. `S:8 L:5 · 29p · 1.5 GB / 1.6 GB · ↓ 505 KB/s · ETA 52s`).

### Buttons, Controls & Forms
- **Do** use `primary_btn`, `action_btn`, `tab_btn`, `icon_btn`, `toggle_switch`, and `text_input_box` from `theme/tokens.blood`.
- **Don't** clutter readout panels with redundant utility buttons (e.g. "Copy IP", "Refresh") unless the user explicitly needs them there.
- **Don't** render verbose keybinding help footers on simple edit modals (e.g. omit `Tab/↑↓ field · Enter/Ctrl+S save · Esc` lines when `[Cancel]` / `[Save]` buttons already communicate the actions).

### Top Bar & Motion
- Top-bar pills use `bar_pill_style` with identical horizontal padding active vs. inactive (zero layout jitter).
- Use subtle icon pulsing **only** for active background transfers/operations (e.g. `evosync` syncing, `evotorrent` downloading). Keep idle chrome completely still.

---

## 7. Verification Checklist (Required Before Finishing UI Changes)

1. `blood check --all-errors && blood test && blood lint --no-color && blood lint --dead --no-color` — `0` findings, `0` dead, purity, HIG, WCAG, and TUI layout audits green.
2. **GPU windows**: capture live with `evo ipc shell screenshot /tmp/shot.png [bar|popout|overlay|osd|notify]` and visually inspect the image.
3. **Full desktop / monitor**: capture with `evosnap -f -s -o /tmp/screen.png` (never `grim`).

---

## 8. Deterministic Enforcement

These HIG rules are mechanically enforced on every `blood test` run — violations fail the build automatically:

- **[config/hig_tests.blood](../config/hig_tests.blood)** — Auto-scans every `.blood` file under `bar/`, `overlays/`, `evopanel/`, `evogit/`, `evodash/`, `evoplayer/`, and `evotop/tui/` to reject raw `size_pt:` font literals, hardcoded RGB/hex color literals, redundant modal help footers (`Enter/Ctrl+S`, `Ctrl+S save`), legacy external tool invocations (`grim`, `wl-copy`, `cliphist`, `notify-send`), and GPU/TUI toolkit API drift (`Tone`, `tone_color`, `fieldset_legend_meta`, `solid_bar`).
- **[config/purity_tests.blood](../config/purity_tests.blood)** — Enforces `<= 800` lines/file and pure view boundaries (zero `proc.`, `std.sys.Process`, `std.sys.Net`, or `extern` in GPU/TUI views).
- **[theme/verify_tests.blood](../theme/verify_tests.blood)** — Verifies strict monotonicity of all typography/spacing/radius/border/icon scales, runs headless `ui.lint_layout_frame` on GPU primitives, and checks WCAG AA contrast floors (`fg/bg >= 4.5`, `muted/bg >= 3.0`, `on_fill >= 3.0`) across **every shipped theme** in `evoshell/themes/`.
- **Per-TUI layout audits** (`evopanel`, `evogit`, `evodash`, `evoplayer`, `evotop/tui`) — Headless `tui.audit_frame` + `tui.lint_layout` across desktop and compact widths.
