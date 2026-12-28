# Agent guide

Desktop shell for Hyprland — native Blood workspace at repo root (`evobar`, `evodesk`, `evolock`, `evodash`, `evogit`, `evopanel`, `evoplayer`, `evotop`, `evotop-tui`, `evoctl`, + C desktop bridges), `evoshell/` themes/runtime assets/helper scripts, and shared Arch/Hyprland dotfiles (`.bashrc`, `.config/`, `.install/`, `scripts/link-dotfiles`). Zero Quickshell. Per-host overrides live in gitignored `hosts/` and private URLs/hosts live in `pass` (`evoshell/config/*`).

## Paths

```bash
EVOSHELL_ROOT="${EVOSHELL_ROOT:-$HOME/Projects/evoshell/evoshell}"
EVOSHELL_LIB="${EVOSHELL_LIB:-$HOME/.local/lib/evoshell/bin}"
EVOSHELL_BIN="${EVOSHELL_BIN:-$EVOSHELL_LIB}"
EVOSHELL_CONFIG="${EVOSHELL_CONFIG:-$HOME/.config/evoshell}"
EVOSHELL_STATE="${EVOSHELL_STATE:-${XDG_STATE_HOME:-$HOME/.local/state}/evoshell}"
EVOSHELL_CACHE="${EVOSHELL_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/evoshell}"
```

Resolved in [`evoshell/bin/evo-paths-lib`](evoshell/bin/evo-paths-lib) and `config/lib.blood`. Secrets and private config go through [`evoshell/bin/evo-secrets-lib`](evoshell/bin/evo-secrets-lib) (`pass` prefix `evoshell/`). Config layout is in [README.md](README.md). Hyprland config lives in `.config/hypr`.

## Layout

| Path | Role |
|------|------|
| `workspace.blood` | Root Blood workspace defining all shared libraries and binaries (`blood-lint.json` enables `lexicon: true`) |
| `theme/` | Canonical GPU design tokens (`tokens.blood` — 6 whole-`pt` type tokens `8/9/11/13/16/18pt`, palette, FieldsetBox, buttons, sliders) |
| `evotui/` | Shared Blood TUI library (`palette`, `fieldset`, `widgets`, `watcher`) used by all Blood TUIs |
| `charts/` | Shared GPU canvas charts (sparklines, split area charts, bar/line charts) |
| `config/`, `ipc/`, `proc/`, `sys/` | Shared config/path helpers, NDJSON Unix-socket IPC, process spawning, `inotify`/socket/host shims |
| `bar/` | `evobar` status bar + floating/detachable hover panels (EvoSync, Watch, GitHub, Secmon, Network/Torrents, Bluetooth, Display, Audio, Markets, Weather, Calendar, Now Playing) |
| `overlays/` | `evodesk` layer-shell daemon (Power, Clipboard + Noto Color Emoji, Runner + inline math + live `theme`/`wall` thumbnail grids, Look settings, OSD, Notifications, Polkit prompt, 4-output Wallpaper) |
| `lock/` | `evolock` (`ext-session-lock-v1` + Cairo + xkbcommon + `libpam` C shim) |
| `evodash/` | `evodash` native Blood terminal TUI dashboard (`evodashw`, `--class=evo.dashw`, Shopify/Monitor/AI/Cloudflare) |
| `evogit/` | `evogit` native Blood GitHub TUI popout (Ghostty `--class=evo.git`; binary linked as `evogit-tui`, wrapper as `evogit`) |
| `evopanel/` | `evopanel` shared Blood TUI for the bar hover/detachable panels (linked as `evopanel-tui`) |
| `evoplayer/` | `evoplayer` native Blood music player TUI (Ghostty `--class=evo.player`, talks to headless `evoplayer serve` over Unix socket; binary linked into `~/.local/lib/evoshell/libexec/evoplayer`) |
| `evotop/` | `evotop` multi-host telemetry daemon (`evotop serve`), CLI (`evotop`), and terminal UI (`evotop-tui`; Ghostty `--class=evo.top`) |
| `evoctl/` | `evoctl` / `evo` CLI — IPC (`$XDG_RUNTIME_DIR/evoshell/ipc.sock`), native notifications (`evo notify send`), and native clipboard (`evo clip`) |
| `bridges/` | Lightweight C desktop bridges (`evo-clip-bridge`, `evo-idle-bridge`, `evo-notify-bridge`, `evo-polkit-bridge`, `evo-tray-bridge`) spawned by `evodesk` |
| `evoshell/` | Themes, systemd user units, helper scripts (`evoshell/bin/`), and module data/helpers (`evoshell/modules/`) |
| `.bashrc`, `.config/`, `.install/` | Shared bash/Hyprland/terminal/editor dotfiles and Arch workstation bootstrapper (`scripts/link-dotfiles`) |
| `hosts/` (gitignored) | Per-host/per-user static overlays applied via `scripts/apply-host` (private; never committed) |

### Keybindings & UI behavior

- `Super+Space` opens Yazi; `Super+Return` opens Ghostty; `Super+Alt+Return` opens Antigravity (`agy`).
- `Super+R` opens Runner (`evo.sys.runner` — apps, inline math, or type `theme` / `wall` for thumbnail grids).
- `Super+V` opens Clipboard & Emoji (`evo.sys.clipboard`).
- `Super+Escape` opens Power (`evo.power`); `Super+L` locks via `evolock`.
- `Super+Home` opens Theme picker (`evo.sys.runner` pre-filled with `theme `); `evo.sys.menu` opens Look settings.
- `Super+Alt+W` toggles `evodashw` (Dashboard); `Super+Alt+P` toggles `evoplayer`; `Super+Alt+T` toggles `evotop`.
- `PRINT` / `Super+Shift+S` launches `evosnap`.
- `Super+F5` restarts `evobar.service` and `evodesk.service` (`evo system restart`).

## Building, IPC, and reload

All Blood binaries compile from the repo root with Blood `0.0.25`. `package.lock` pins the `pkg/*` commit.

```bash
unset BLOOD_CC
blood check --all-errors
blood test
blood lint --no-color
blood lint --dead --no-color

# Build atomically into .build/ so running binaries are never overwritten in place:
blood build --release --lto thin bar.main -o .build/evobar.tmp && mv -f .build/evobar.tmp .build/evobar
blood build --release --lto thin overlays.main -o .build/evodesk.tmp && mv -f .build/evodesk.tmp .build/evodesk
blood build --release --lto thin evoctl.main -o .build/evoctl.tmp && mv -f .build/evoctl.tmp .build/evoctl
blood build --release --lto thin evodash.main -o .build/evodash.tmp && mv -f .build/evodash.tmp .build/evodash
blood build --release --lto thin evogit.main -o .build/evogit.tmp && mv -f .build/evogit.tmp .build/evogit
blood build --release --lto thin evopanel.main -o .build/evopanel.tmp && mv -f .build/evopanel.tmp .build/evopanel
blood build --release --lto thin evoplayer.main -o .build/evoplayer.tmp && mv -f .build/evoplayer.tmp .build/evoplayer
blood build --release --lto thin evotop.main -o .build/evotop.tmp && mv -f .build/evotop.tmp .build/evotop
blood build --release --lto thin evotop_tui.main -o .build/evotop-tui.tmp && mv -f .build/evotop-tui.tmp .build/evotop-tui
blood build --release --lto thin lock.main -o .build/evolock.tmp && mv -f .build/evolock.tmp .build/evolock
```

Runtime IPC, native clipboard/notifications, and service management:

```bash
evo ipc shell ping|status|reloadConfig|screenshot <path.png> [bar|popout|overlay|osd|notify]|summon|hide|toggle <panel> [payloadJson]
evo ipc evo.sys.media.audio stepUp|stepDown|toggleMute
evo ipc evo.sys.polkit expect "<command>" "<reason>"
evo notify send -a <app> [-u low|normal|critical] [-t ms] "Headline" "Body"
evo clip ping|copy [-n] [-t MIME] [text]|paste|list [N]|select <id>|preview <id>|delete <id>|clear
evo system restart
systemctl --user status evobar.service evodesk.service
journalctl --user -u evobar.service -u evodesk.service -f
```

| Change | Action |
|--------|--------|
| `bar/`, `theme/` | Rebuild `bar.main` and `systemctl --user restart evobar.service` |
| `overlays/`, `theme/`, `bridges/` | Rebuild `overlays.main` / bridge and `systemctl --user restart evodesk.service` |
| `evoctl/` | Rebuild `evoctl.main` (`~/.local/bin/evo` and `~/.local/bin/evoctl` symlink to `.build/evoctl`) |
| `evodash/`, `evogit/`, `evopanel/`, `evoplayer/`, `evotop/`, `evotui/` | Rebuild affected TUI binary and reopen window |
| `~/.config/evoshell/shell.json`, `theme.json`, `hypr-looks.json` | Live (watched/polled) |
| `.config/hypr/` | `hyprctl reload` |

## Operational Notes & Agent Gotchas

- **Always `unset BLOOD_CC` before `--lto` builds**: Blood `0.0.25` no longer needs the `blood-cc` wrapper and rejects `--lto thin` if `BLOOD_CC` does not match `clang*`.
- **Keep repos clean of `.blood/`**: Do not leave stale `.blood/` store directories; Blood `0.0.25` warns on them.
- **File size, lint, and test naming gates**: `config/purity_tests.blood` enforces `<= 800` lines per `.blood` file and pure GPU/TUI views. Split test files must end with `_tests.blood` (e.g. `verify_2_tests.blood`, never `verify_tests_2.blood`), or Blood compiles them into release binaries. Keep `blood lint` (`lexicon: true`) and `blood lint --dead` at 0 findings.
- **Screenshots & visual verification (zero `grim`)**:
  - Live `evobar` / `evodesk` GPU windows: `evo ipc shell screenshot /tmp/shot.png [bar|popout|overlay|osd|notify]`.
  - Full monitor / desktop capture: `evosnap -f -s -o /tmp/screen.png` (add `-m DP-1` to pick a monitor; uses native Wayland `ext-image-copy-capture-v1`).
  - TUI panels (`evopanel`, `evogit`, `evodash`, `evoplayer`, `evotop-tui`): run `blood test` first — headless tests run `tui.audit_frame` and `tui.lint_layout` across desktop and compact widths.
- **Use native `evo notify` and `evo clip` (not `notify-send` / `wl-copy` / `cliphist`)**:
  - `evo notify send` writes straight to `evodesk`'s `ipc.sock`. `evo-notify-bridge` remains only for third-party D-Bus apps.
  - `evo-clip-bridge` (`ext-data-control-v1`, spawned by `evodesk`) owns Wayland selections and persists history under `$EVOSHELL_STATE/clipboard/{index.tsv,items/}` over `$XDG_RUNTIME_DIR/evoshell/clip.sock`. Do not launch `wl-paste --watch` or `cliphist`.
- **Systemd user units — never `systemctl --user reenable` symlinked units**: `reenable` deletes symlinks in `~/.config/systemd/user/` before re-enabling (`not-found`). Remove stale `default.target.wants/*.service` symlinks manually, run `systemctl --user daemon-reload`, then `systemctl --user enable <unit>`. Graphical services (`evoshell`, `evobar`, `evodesk`) belong in `WantedBy=graphical-session.target`, not `default.target`. Always `stop` legacy services before `disable --now` so old processes release `ipc.sock`.
- **Git branches & GitHub CLI**: All 6 Blood repos (`evoshell`, `evoplayer`, `evosync`, `evosec`, `evosnap`, `evotorrent`) use the `blood` branch (not `main`). Never push without user confirmation. `gh` is not logged in interactively; when needed, pass `GH_TOKEN="$(pass show evoshell/github/gh-token | head -n 1)"` (never print the token) and use SSH remotes (`git@github.com:sebday/...`).
- **Deploying to laptop**: Run `scripts/evolaptop` (builds locally and stages/deploys binaries + bridges over SSH).
- **Secrets & monitors**: Do not commit `pass` secrets. This repo is a personal reinstall, so committed monitor names stay; per-machine monitors live in `~/.config/hypr-local/monitors.lua`.

## Privilege escalation

Agent-launched root commands use the `evodesk` polkit password box (`evo-polkit-bridge`), not a terminal `sudo` prompt. Do not run `sudo` from a shell with no TTY.

```bash
cmd=(/usr/bin/true)
evo ipc evo.sys.polkit expect "${cmd[*]}" "Agent needs to run a privileged check"
pkexec --disable-internal-agent "${cmd[@]}"
```

The reason appears on the next matching prompt within a minute. Run one `pkexec` at a time.

## Companion Repos

- **Evoplayer** (`~/Projects/evoplayer`, branch `blood`): Headless Blood music daemon (`evoplayer serve`), CLI (`~/.local/bin/evoplayer`), DSP/EQ, library DB, and MPRIS bridge (TUI lives in `evoshell/evoplayer/`).
- **Evosnap** (`~/Projects/evosnap`, branch `blood`): Native Blood Hyprland screenshot overlay and CLI (`~/.local/bin/evosnap`, zero `grim`). `PRINT` and `Super+Shift+S` launch it.
- **Evosync** (`~/Projects/evosync`, branch `blood`): Native two-way Google Drive sync daemon & CLI (`~/.local/bin/evosync`, `evosync.service`).
- **Evotorrent** (`~/Projects/evotorrent`, branch `blood`): Standalone Blood BitTorrent engine & CLI (`~/.local/bin/evotorrent`, `evotorrent.service`, TCP 51413, writes `$EVOSHELL_CACHE/evotorrent/status.json`).
- **Evosec** (`~/Projects/evosec`, branch `blood`): Blood security/host audit collector & Telegram digest CLI.
