# EvoShell Human Interface Guidelines (HIG)

Design system, interaction contracts, and automated enforcement rules for EvoShell's native Blood interfaces: GPU surfaces (`bar/`, `overlays/`, `theme/`) and terminal TUIs (`evotui/`, `evopanel/`, `evogit/`, `evodash/`, `evoplayer/`, `evotop/tui/`).

*(Out of scope for the workspace scanner: `lock/` is a small Cairo/PAM C shim, and `evosnap` lives in its own companion repo with its own purity suite.)*

---

## 1. Core Principles

1. **Restraint over chrome** — Every line, border, badge, and button must earn its pixels. Prefer clean hierarchy and whitespace over decorative backgrounds, icons, or redundant headers.
2. **Content-fitted geometry** — Floating popouts and TUI panels size tightly to their content. Never pad panels with dead vertical space or oversized fixed heights.
3. **One grammar across GPU and TUI** — Whether rendered in `pkg/ui` (`evobar`, `evodesk`) or Ghostty TUI (`evotui/`), every surface shares the same fieldset framing, density, status tones, and typography hierarchy.
4. **Tokenized design attributes** — Never invent raw font sizes (`size_pt:`), hardcoded RGB/hex colors, spacing rhythm, radii, or border widths in view code. Compose from `theme/tokens.blood` (GPU) and `evotui/` (TUI). Widget-specific layout geometry (e.g. heatmap cell sizes, scroll viewport caps) may live in the widget.
5. **Single live theme source** — Both GPU and TUI loaders read `colors.toml` from `theme_dir` and overlay the 5 live keys (`background`, `mantle`, `foreground`, `accent`, `urgent`) from `$EVOSHELL_STATE/theme.json`; font family resolves `$EVOSHELL_CONFIG/font.json` then `$EVOSHELL_STATE/theme.json`. Surfaces react live via `inotify`.
6. **Pure views, verified layouts** — View files perform zero host process/network/FFI calls (`config/purity_tests.blood`). All 5 TUI packages pass `tui.audit_frame` and `tui.lint_layout` across desktop and compact widths.

---

## 2. Surfaces & Bar-Click Mapping

| Surface | Opened By | Stack & Geometry |
| --- | --- | --- |
| **Top/bottom status bar** (`evobar`) | Always-on layer-shell (`evobar.service`) | `pkg/ui` + `theme/` (`BAR_HEIGHT` = 30px / 42px Windows mode) |
| **System overlays** (`evodesk`) | `Super+R` Runner, `Super+V` Clipboard/Emoji, `Super+Escape` Power, Look menu, OSD, Notifications, Wallpaper | `pkg/ui` layer-shell + `theme/` |
| **Bar popout panels** (`evopanel`, `evogit`) | Clicking bar tray pills (`Steam`, `EvoSync`, `Watch`, `Network`, `Wi-Fi`, `Bluetooth`, `Displays`, `Volume`, `Battery`, `BTC`, `SPCX`, `Weather`, `Calendar`, `GitHub`) | Floating Ghostty TUI — **40 cols** (`432px`), height fitted to content |
| **Security panel** (`evopanel secmon`) | Clicking Secmon pill | Floating Ghostty TUI — **50 cols** (`532px`) for multi-host finding lines |
| **Polkit Auth dialog** (`evopanel polkit`) | `pkexec` via `evo-polkit-bridge` -> `evodesk` | Centered, pinned floating Ghostty TUI — **40×8** (`432×192px`) |
| **Full-screen TUI apps** (`evodash`, `evoplayer`, `evotop-tui`) | `Super+Alt+W`, `Super+Alt+P`, `Super+Alt+T` | Tiled/workspace Ghostty TUI + `evotui/` |
| **Third-party apps** (Brave, Ghostty, Yazi, `mpv`) | User launch | Thin theme-token configs exported from `theme.json` |

*(GPU popout views in `bar/popout_*.blood` remain for detach/window-mode fallback.)*

---

## 3. Typography & Icon Scale (`theme/tokens.blood`)

Blood rasterizes `ui.Font.size_pt` at 72 DPI, so the stored `f32` values are logical pixels (`pt * 4 / 3` at 96 DPI). Use **only** the 6 whole-`pt` type tokens and canonical icon tokens:

| Token | Logical px | Role |
| --- | ---: | --- |
| `TYPE_BODY` (`8pt`) | `10.67` | Bar pills, FieldsetBox legends, badges, captions, buttons, compact metadata |
| `TYPE_SUB` (`9pt`) | `12.0` | Secondary metadata (artist/album, clocks, KPI units, telemetry subtitles) |
| `TYPE_UI` (`11pt`) | `14.67` | Primary desktop UI text (Runner, Clipboard, notification body, card titles) |
| `TYPE_TERM` (`13pt`) | `17.33` | Terminal base, dashboard headers, track titles, host names, notification titles |
| `TYPE_KPI_SM` (`16pt`) | `21.33` | Compact KPI figures |
| `TYPE_KPI` (`18pt`) | `24.0` | Primary KPI figures & Now Playing headline |

- **Icon glyph tokens** (`FACE_ICON`): `ICON_XS` (12), `ICON_SM` (14), `ICON_MD` (16), `ICON_LG` (20), `ICON_XL` (24), `HEADER_ICON_PT` (30).
- **Icon button box sizes**: `ICON_BTN_SM` (24), `ICON_BTN_MD` (28), `ICON_BTN_LG` (34), `HEADER_ICON_BOX` (36).
- **Truncation**: Always truncate on Unicode scalar/display-width boundaries (`theme.truncate_utf8`, `evotui.truncate_width`, or `std.text.floor_char_boundary`) with `"…"` — never slice raw UTF-8 bytes.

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

## 5. Color, Semantic Tones & Contrast Floors

Never hardcode RGB or hex color literals in UI views. Map semantic roles through `theme.Palette` / `evotui.TuiPalette`:

- **Surfaces**: `bg` (window), `mantle` (FieldsetBox / input interior), `divider` (1px borders & rules)
- **Ink**: `fg` (primary text), `muted` (secondary metadata, legends, inactive labels), `on_fill(col, pal)` (highest-contrast ink on filled accent/status buttons)
- **Unified `Tone` enum** (`theme.Tone` on GPU, `evotui.Tone` on TUI, resolved via `tone_color(pal, tone)`):
  - `Fg` / `Muted` — primary and secondary text
  - `Accent` — active selection, focus border, primary CTA
  - `Green` — healthy, connected, active download, positive delta
  - `Blue` / `Cyan` / `Magenta` — informational / neutral accents
  - `Yellow` / `Orange` — queued, warning, degraded, syncing
  - `Urgent` — error, destructive action, offline/failed
- **Contrast floors across all shipped themes**:
  - Primary text (`fg` on `bg`): **>= 4.5:1** (WCAG 2.1 AA normal text).
  - Muted metadata (`muted` on `bg`) and filled-control ink (`on_fill` on `accent`/`green`/`urgent`): **>= 3.0:1** (WCAG 2.1 AA UI component / large-bold floor).

---

## 6. Component Rules

### Fieldset Framing (`theme.open_fieldset` / `theme.fieldset_legend_meta`, `evotui.NotchText`)
- Frame logical sections with a rounded FieldsetBox and bold top-left legend (plus optional superscript hotkey `¹`–`⁹` in TUI).
- Place concise section-level metadata in the **top-right border notch** (e.g. IP address, username, item count, active transfer rate) instead of burning an extra summary row inside the box.
- Do not nest FieldsetBoxes inside FieldsetBoxes.

### Lists & Rows
- Keep resting rows borderless and transparent (no solid colored background slabs on status/queue cards). Apply hover/selection tint only via `selectable_row_style` or subtle TUI focus highlight.
- Reserve leading `▸` strictly for active cursor selection or expandable tree nodes — never as an idle decoration on inactive rows.

### Multi-Line Progress Cards (Torrents, Sync Transfers)
Use a 3-line vertical rhythm:
1. **Title** — full width, truncated cleanly with `…`.
2. **Progress bar + status** — horizontal bar (`theme.progress_bar` on GPU, `evotui.solid_bar` / `evotui.draw_meter_bar` on TUI) with percentage and compact status badge.
3. **Stats line** — muted single line with `·`-separated telemetry (or `Tone.Urgent` error text on failure).

### Buttons, Controls & Motion
- Use canonical controls (`primary_btn`, `action_btn`, `tab_btn`, `icon_btn`, `toggle_switch`, `text_input_box`).
- Omit redundant utility buttons ("Copy IP", "Refresh") on readout panels and omit verbose keybinding help footers on edit/auth modals where `[Cancel]` / `[Save]` / `[Authorize]` already communicate the actions.
- Top-bar pills use `bar_pill_style` with identical horizontal padding active vs. inactive (zero jitter). Pulse bar icons **only** during active background transfers (`evosync` syncing, `evotorrent` downloading).

---

## 7. Interaction, Focus, Dialogs & States

- **Keyboard grammar (TUIs & overlays)**:
  - `Esc` — clear active filter/input, close modal, or dismiss popout (`Ctrl+C` also cancels dialogs).
  - `Enter` — activate selected item or submit active input/dialog.
  - `Tab` / `1`–`9` — cycle or jump between numbered fieldset sections.
  - `↑`/`↓` or `j`/`k` — move selection; mouse wheel scrolls lists.
  - `/` — open inline filter (when supported); `r` — refresh; `?` — toggle centered help modal (only in complex multi-pane apps).
- **Dialog anatomy**:
  - **Auth (`evopanel polkit`)**: centered, pinned 40×8 rounded fieldset (`¹Authenticate`, username in top-right notch), 1–2 line reason, masked `●` input (zeroized immediately on send/cancel), `[Cancel]` + `[Authorize]`.
  - **System (`Power`, `Look`)**: centered GPU overlay card (`overlay_card_style`), keyboard + click selection, immediate `Esc` dismiss.
  - **Edit modals (`evoplayer` tags)**: clean labeled fields + `[Cancel]` / `[Save]` right-aligned, no redundant shortcut footer.
- **Loading, Empty & Error states**:
  - **Loading**: paint immediately on open with the 10-frame Braille spinner (`evotui.spinner_frame`) while data fetches asynchronously.
  - **Empty**: single centered muted phrase (e.g. `"No torrents"`, `"No clipboard entries"`) — never an empty broken frame.
  - **Error**: surface concise `Tone.Urgent` message inline (or border color switch on auth retry) without blocking retry or dismiss.

---

## 8. Verification Checklist (Required Before Finishing UI Changes)

1. `blood check --all-errors && blood test && blood lint --no-color && blood lint --dead --no-color` — `0` findings, `0` dead, all purity, HIG, WCAG, and TUI layout audits green.
2. **GPU windows**: capture live with `evo ipc shell screenshot /tmp/shot.png [bar|popout|overlay|osd|notify]` and inspect the PNG.
3. **Full desktop / monitor**: capture with `evosnap -f -s -o /tmp/screen.png` (never `grim`).

---

## 9. Deterministic Enforcement (What `blood test` Mechanically Checks)

Every check below runs automatically on `blood test` and fails the build on regression:

- **[config/hig_tests.blood](../config/hig_tests.blood)** — Auto-scans every non-test `.blood` file under `bar/`, `overlays/`, `evopanel/`, `evogit/`, `evodash/`, `evoplayer/`, and `evotop/tui/` to reject:
  - GPU `size_pt: <digit>` raw font literals in `bar/` and `overlays/`.
  - Hardcoded `ui.Color.rgb`/`rgba`/`from_rgb(<digit>`, `tui.Color.rgb(<digit>`, and quoted `"#rrggbb"` color literals.
  - Redundant modal help footer strings (`"Enter/Ctrl+S"`, `"Ctrl+S save"`).
  - Legacy external tool literals (`"grim"`, `"wl-copy"`, `"cliphist"`, `"notify-send"`).
  - Toolkit API drift (`theme`/`evotui` `Tone` & `tone_color`, `fieldset_legend_meta`, `solid_bar`), `AGENTS.md` -> `docs/HIG.md` linkage, and presence of both `tui.audit_frame(` and `tui.lint_layout(` across all 5 TUI test suites.
- **[config/purity_tests.blood](../config/purity_tests.blood)** — Enforces `<= 800` lines/file workspace-wide, pure core packages, and 32 GPU/TUI view files free of `proc.`, `std.sys.Process`, `std.sys.Net`, and `extern`.
- **[theme/verify_tests.blood](../theme/verify_tests.blood)** — Verifies strict monotonicity of `TYPE_*`, `SPACE_*`, `RADIUS_*`, `BORDER_*`, `ICON_*`, and `ICON_BTN_*` scales, all 10 `Tone` mappings, headless `ui.lint_layout_frame` on GPU primitives, and contrast floors (`fg/bg >= 4.5`, `muted/bg >= 3.0`, `on_fill(accent/green/urgent) >= 3.0`) across all 11 shipped themes in `evoshell/themes/`.
- **TUI layout audits (`evogit`, `evodash`, `evopanel`, `evoplayer`, `evotop/tui`)** — All 5 TUI packages run both `tui.audit_frame` and `tui.lint_layout` across desktop and compact widths.
