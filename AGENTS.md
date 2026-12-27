# Agent guide

Desktop shell for Hyprland — native Blood workspace at repo root (`evobar`, `evodesk`, `evolock`, `evodash` (`evodashw`/`evodashh`), `evogit`, `evopanel`, `evoplayer`, `evotop`, `evotop-tui`, `evoctl`, + C desktop bridges), `evoshell/` themes/runtime assets/helper scripts, and shared Arch/Hyprland dotfiles (`.bashrc`, `.config/`, `.install/`, `scripts/link-dotfiles`). Zero Quickshell. Per-host overrides live in gitignored `hosts/` and private URLs/hosts live in `pass` (`evoshell/config/*`).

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
| `workspace.blood` | Root Blood workspace defining all shared libraries and binaries |
| `theme/` | Canonical GPU design tokens (`tokens.blood` — 6 whole-`pt` type tokens `8/9/11/13/16/18pt`, palette, FieldsetBox, buttons, sliders) |
| `evotui/` | Shared Blood TUI library (`palette`, `fieldset`, `widgets`, `watcher`) used by all Blood TUIs |
| `charts/` | Shared GPU canvas charts (sparklines, split area charts, bar/line charts) |
| `config/`, `ipc/`, `proc/`, `sys/` | Shared config/path helpers, NDJSON Unix-socket IPC, process spawning, `inotify`/socket/host shims |
| `bar/` | `evobar` status bar + floating/detachable hover panels (EvoSync, Watch, GitHub, Secmon, Bluetooth, Display, Audio, Markets, Weather, Calendar, Now Playing) |
| `overlays/` | `evodesk` layer-shell daemon (Power, Clipboard + Noto Color Emoji, Runner + inline math + live `theme`/`wall` thumbnail grids, Look settings, OSD, Notifications, Polkit prompt, 4-output Wallpaper) |
| `lock/` | `evolock` (`ext-session-lock-v1` + Cairo + xkbcommon + `libpam` C shim) |
| `evodash/` | `evodash` native Blood terminal TUI dashboards: Work (`evodashw`, `--class=evo.dashw`, Shopify/Monitor/AI/Cloudflare) and Home (`evodashh`, `--home`, `--class=evo.dashh`, BTC/SPCX/GitHub/Watch/Weather/Clock/Security/EvoSync/Bluetooth) |
| `evogit/` | `evogit` native Blood GitHub TUI popout (Ghostty `--class=evo.git`; binary linked as `evogit-tui`, wrapper as `evogit`) |
| `evopanel/` | `evopanel` shared Blood TUI for the bar hover/detachable panels |
| `evoplayer/` | `evoplayer` native Blood music player TUI (Ghostty `--class=evo.player`, talks to headless `evoplayer serve` over Unix socket; binary linked into `~/.local/lib/evoshell/libexec/evoplayer`) |
| `evotop/` | `evotop` multi-host telemetry daemon (`evotop serve`), CLI (`evotop`), and terminal UI (`evotop-tui`; Ghostty `--class=evo.top`) |
| `evoctl/` | `evoctl` Unix-socket IPC CLI (`$XDG_RUNTIME_DIR/evoshell/ipc.sock`) |
| `bridges/` | Lightweight C desktop bridges (`evo-idle-bridge`, `evo-notify-bridge`, `evo-polkit-bridge`, `evo-tray-bridge`) spawned by `evodesk` |
| `evoshell/` | Themes, systemd user units, helper scripts (`evoshell/bin/`), and module data/helpers (`evoshell/modules/`) |
| `.bashrc`, `.config/`, `.install/` | Shared bash/Hyprland/terminal/editor dotfiles and Arch workstation bootstrapper (`scripts/link-dotfiles`) |
| `hosts/` (gitignored) | Per-host/per-user static overlays applied via `scripts/apply-host` (private; never committed) |

### Keybindings & UI behavior

- `Super+Space` opens Yazi; `Super+Return` opens Ghostty; `Super+Alt+Return` opens Antigravity (`agy`).
- `Super+R` opens Runner (`evo.sys.runner` — apps, inline math, or type `theme` / `wall` for thumbnail grids).
- `Super+V` opens Clipboard & Emoji (`evo.sys.clipboard`).
- `Super+Escape` opens Power (`evo.power`); `Super+L` locks via `evolock`.
- `Super+Home` opens Theme picker (`evo.sys.runner` pre-filled with `theme `); `evo.sys.menu` opens Look settings.
- `Super+Alt+W` toggles `evodashw` (Work); `Super+Alt+H` toggles `evodashh` (Home); `Super+Alt+P` toggles `evoplayer`; `Super+Alt+T` toggles `evotop`.
- `Super+F5` restarts `evobar.service` and `evodesk.service` (`evo system restart`).

## Building, IPC, and reload

All Blood binaries compile from the repo root with `BLOOD_CC`:

```bash
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood check
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood test
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin bar.main -o .build/evobar
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin overlays.main -o .build/evodesk
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin evodash.main -o .build/evodash
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin evogit.main -o .build/evogit
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin evopanel.main -o .build/evopanel
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin evoplayer.main -o .build/evoplayer
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin evotop.main -o .build/evotop
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin evotop_tui.main -o .build/evotop-tui
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin lock.main -o .build/evolock
BLOOD_CC="$HOME/.local/libexec/blood-cc" blood build --release --lto thin evoctl.main -o .build/evoctl
```

Runtime IPC & service management:

```bash
evo ipc shell ping|status|reloadConfig|summon|hide|toggle <panel> [payloadJson]
evo ipc evo.sys.media.audio stepUp|stepDown|toggleMute
evo ipc evo.sys.polkit expect "<command>" "<reason>"
evo system restart
systemctl --user status evobar.service evodesk.service
journalctl --user -u evobar.service -u evodesk.service -f
```

| Change | Action |
|--------|--------|
| `overlays/`, `theme/` | Rebuild `overlays.main` and `systemctl --user restart evodesk.service` |
| `evodash/`, `evoplayer/`, `evotop/`, `evotui/` | Rebuild affected TUI binary and reopen window |
| `~/.config/evoshell/shell.json`, `theme.json`, `hypr-looks.json` | Live (watched/polled) |
| `.config/hypr/` | `hyprctl reload` |

Do not commit `pass` secrets. This repo is a personal reinstall, so committed monitor names stay. Machine monitors live in `~/.config/hypr-local/monitors.lua`.

## Privilege escalation

Agent-launched root commands use the `evodesk` polkit password box (`evo-polkit-bridge`), not a terminal `sudo` prompt. Do not run `sudo` from a shell with no TTY.

```bash
cmd=(/usr/bin/true)
evo ipc evo.sys.polkit expect "${cmd[*]}" "Agent needs to run a privileged check"
pkexec --disable-internal-agent "${cmd[@]}"
```

The reason appears on the next matching prompt within a minute. Run one `pkexec` at a time.

## Companion Repos

- **Evoplayer** (`~/Projects/evoplayer`): Headless Blood music daemon (`evoplayer serve`), CLI (`~/.local/bin/evoplayer`), DSP/EQ, library DB, and MPRIS bridge (TUI now lives in `evoshell/evoplayer/`).
