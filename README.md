# EvoShell

My Hyprland desktop shell, themes, personal Arch/Hyprland/terminal/editor dotfiles, machine bootstrapper (`.install/`), and native [Blood](https://github.com/anomalyco/blood) (`v0.0.25`) desktop apps.

Massive thanks to [Vaxry](https://blog.vaxry.net/) for reigniting my long-time love for [tinkering](https://sebday.dev/2025/07/18-desktop-appreciation/) with my desktop.

Thank you to [DHH](https://world.hey.com/dhh) for Omarchy with loads of cool ideas to copy.

Thank you to [Bjarne](https://github.com/bjarneo) for some gorgeous themes.

## Themed websites, X, Obsidian & more

The companion `webthemes` extension themes websites in Brave from the live palette served on `127.0.0.1:8008` by `evotheme serve` (`evotheme.service`); `evotheme` also paints Brave chrome via managed policy, GTK, Ghostty, Yazi, and all native Blood GPU/TUI surfaces from the same compiled `$EVOSHELL_STATE/theme.json`.

[![Themed websites, X, Obsidian & more](evoshell/themes/shared/screenshots/themed-apps.jpg)](evoshell/themes/shared/screenshots/themed-apps.jpg)

## Themes

### Blood
[![screenshot](evoshell/themes/blood/preview.png)](evoshell/themes/blood/preview.png)

### Catppuccin
[![screenshot](evoshell/themes/catppuccin/preview.png)](evoshell/themes/catppuccin/preview.png)

### Darkula
[![screenshot](evoshell/themes/darkula/preview.png)](evoshell/themes/darkula/preview.png)

### Everforest
[![screenshot](evoshell/themes/everforest/preview.png)](evoshell/themes/everforest/preview.png)

### Gruvbox
[![screenshot](evoshell/themes/gruvbox/preview.png)](evoshell/themes/gruvbox/preview.png)

### Lumon
[![screenshot](evoshell/themes/lumon/preview.png)](evoshell/themes/lumon/preview.png)

### Matte Black
[![screenshot](evoshell/themes/matte-black/preview.png)](evoshell/themes/matte-black/preview.png)

### Nord
[![screenshot](evoshell/themes/nord/preview.png)](evoshell/themes/nord/preview.png)

### Osaka Jade
[![screenshot](evoshell/themes/osaka-jade/preview.png)](evoshell/themes/osaka-jade/preview.png)

### Rosé Pine
[![screenshot](evoshell/themes/rose-pine/preview.png)](evoshell/themes/rose-pine/preview.png)

### Rose Pink
[![screenshot](evoshell/themes/rose-pink/preview.png)](evoshell/themes/rose-pink/preview.png)

## Windows mode
[![screenshot](evoshell/themes/shared/screenshots/windows-mode.png)](evoshell/themes/shared/screenshots/windows-mode.png)

## Install

### Requirements

- [Blood](https://github.com/anomalyco/blood) `v0.0.25` on `PATH`
- Clang 19+, `jq`, `pass`, Hyprland
- `mise` and `gh` (`gh` comes from mise; the GitHub panel uses it)
- `wgpu-native` v29 installed in `/usr/local` and a Vulkan driver for GPU apps (`evobar`, `evodesk`)
- `package.lock` pins the Blood `pkg/*` commit used by this workspace

Global dev tools (`python`, `node`, `ruby`, `go`, `deno`, `npm`, `@shopify/cli`, `wrangler`, `yt-dlp`, `gh`) live in [`.config/mise/config.toml`](.config/mise/config.toml). `.install/installer.sh` runs `mise install` from that config.

### Link & build

From a checkout at `$HOME/Projects/evoshell`:

```bash
bash scripts/link-dotfiles
bash scripts/install
```

`scripts/link-dotfiles` atomically symlinks `.bashrc` and shared `.config/` directories (`hypr`, `bash`, `ghostty`, `fastfetch`, `imv`, `lazygit`, `mise`, `nano`, `yazi`, `mimeapps.list`, browser/Electron flags) into `$HOME`, plus the Sparrow launcher and desktop entry. `scripts/install` links `evoshell/` runtime helpers, built `.build/*` binaries (`evobar`, `evodesk`, `evolock`, `evodash`, `evogit`, `evopanel`, `evoplayer`, `evotop`, `evotop-tui`, `evoctl`, `evocollect`, `evotheme`, and C desktop bridges `evo-clip-bridge`, `evo-idle-bridge`, `evo-notify-bridge`, `evo-polkit-bridge`, `evo-tray-bridge`), `~/.themes`, systemd units (`evoshell`, `evobar`, `evodesk`, `evotheme`, `evosync`), companion repos (`evoplayer`, `evosync`, `evosnap`, `evotorrent`, `evosec`), and seeds missing private machine configs from `pass` when unlocked (`scripts/restore-private-config`). Machine-specific overrides live in gitignored `hosts/<host>/` (applied via `bash scripts/apply-host <host>`) and untracked `~/.config/bash/local`.

All native Blood terminal UIs (`evodash`, `evogit`, `evopanel`, `evoplayer`, and `evotop` daemon/CLI/TUI) live directly in this workspace and share `evotui/`, `config/`, `ipc/`, `proc/`, and `sys/`. UI design tokens and verification gates are defined in [docs/HIG.md](docs/HIG.md).

### Companion Suite (all branch `blood`)

| Repo | Path | Role |
| --- | --- | --- |
| [`evoplayer`](https://github.com/sebday/evoplayer) | `~/Projects/evoplayer` | Headless music daemon (`evoplayer serve`), CLI, DSP/EQ, MPRIS (TUI in `evoshell/evoplayer/`) |
| [`evosnap`](https://github.com/sebday/evosnap) | `~/Projects/evosnap` | Native Wayland Hyprland screenshot overlay & CLI (`PRINT` / `Super+Shift+S`, zero `grim`) |
| [`evosync`](https://github.com/sebday/evosync) | `~/Projects/evosync` | Native two-way Google Drive sync daemon (`evosync serve`) & CLI |
| [`evotorrent`](https://github.com/sebday/evotorrent) | `~/Projects/evotorrent` | Standalone BitTorrent daemon (`evotorrent serve`) & CLI (auto-closes on completion, no seeding) |
| [`evosec`](https://github.com/sebday/evosec) | `~/Projects/evosec` | Security/host audit collector & Telegram digest CLI |

To verify and build the Blood workspace:

```bash
unset BLOOD_CC
scripts/verify-all                                    # check, test, lint, and dead-code across all 6 repos

blood build --release --lto thin bar.main -o .build/evobar.tmp && mv -f .build/evobar.tmp .build/evobar
blood build --release --lto thin overlays.main -o .build/evodesk.tmp && mv -f .build/evodesk.tmp .build/evodesk
blood build --release --lto thin evodash.main -o .build/evodash.tmp && mv -f .build/evodash.tmp .build/evodash
blood build --release --lto thin evogit.main -o .build/evogit.tmp && mv -f .build/evogit.tmp .build/evogit
blood build --release --lto thin evopanel.main -o .build/evopanel.tmp && mv -f .build/evopanel.tmp .build/evopanel
blood build --release --lto thin evoplayer.main -o .build/evoplayer.tmp && mv -f .build/evoplayer.tmp .build/evoplayer
blood build --release --lto thin evotop.main -o .build/evotop.tmp && mv -f .build/evotop.tmp .build/evotop
blood build --release --lto thin evotop_tui.main -o .build/evotop-tui.tmp && mv -f .build/evotop-tui.tmp .build/evotop-tui
blood build --release --lto thin lock.main -o .build/evolock.tmp && mv -f .build/evolock.tmp .build/evolock
blood build --release --lto thin evoctl.main -o .build/evoctl.tmp && mv -f .build/evoctl.tmp .build/evoctl
blood build --release --lto thin evocollect.main -o .build/evocollect.tmp && mv -f .build/evocollect.tmp .build/evocollect
blood build --release --lto thin evotheme.main -o .build/evotheme.tmp && mv -f .build/evotheme.tmp .build/evotheme
```

## Configuration

`EVOSHELL_ROOT` is `evoshell/` in this checkout, recorded in `~/.config/evoshell/environment`.

| Layer | Path | Contents |
|-------|------|----------|
| Shell | `evoshell/shell.json` | Shared notifications, idle, and Shopify defaults |
| Machine | `$EVOSHELL_CONFIG/shell.json` (`~/.config/evoshell/shell.json`) | Per-machine overlay for notifications and local Shopify config |
| Settings | `$EVOSHELL_CONFIG/` (`~/.config/evoshell`) | `ui.json`, `font.json`, `hypr-looks.json` |
| State | `$EVOSHELL_STATE/` (`~/.local/state/evoshell`) | Session, `theme.json`, wallpaper, notification history, weather location |
| Cache | `$EVOSHELL_CACHE/` (`~/.cache/evoshell`) | Dashboard data cache, theme/wallpaper thumbnails, chart history |
| Secrets | `pass` | API tokens under `evoshell/` and `apps/` |

Look settings in `evo.sys.menu` edit `hypr-looks.json`. Hyprland loads `~/.config/hypr-local/monitors.lua` when that file exists. Do not put tokens in JSON.

## Dev

```bash
bash -n scripts/* evoshell/bin/*
scripts/verify-all
evo system restart
journalctl --user -t evoshell -f
```

Plugin ids, IPC, and reload rules are in [AGENTS.md](AGENTS.md); UI tokens and layout gates are in [docs/HIG.md](docs/HIG.md).
