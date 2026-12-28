# EvoShell

My Hyprland desktop shell, themes, personal Arch/Hyprland/terminal/editor dotfiles, machine bootstrapper (`.install/`), and native [Blood](https://github.com/anomalyco/blood) (`v0.0.25`) desktop apps.

Massive thanks to [Vaxry](https://blog.vaxry.net/) for reigniting my long-time love for [tinkering](https://sebday.dev/2025/07/18-desktop-appreciation/) with my desktop.

Thank you to [DHH](https://world.hey.com/dhh) for Omarchy with loads of cool ideas to copy.

Thank you to [Bjarne](https://github.com/bjarneo) for some gorgeous themes.

## Themed websites, X, Obsidian & more

The companion `webthemes` extension themes websites in Brave to the system colours; `evo-theme` also paints Brave chrome via managed policy and Grok Bot from the same palette.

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

`scripts/link-dotfiles` atomically symlinks `.bashrc` and shared `.config/` directories (`hypr`, `bash`, `ghostty`, `fastfetch`, `imv`, `lazygit`, `mise`, `nano`, `yazi`, `mimeapps.list`, browser/Electron flags) into `$HOME`, plus the Sparrow launcher and desktop entry. `scripts/install` links `evoshell/` runtime helpers, built `.build/*` binaries (`evobar`, `evodesk`, `evolock`, `evodash`, `evogit`, `evopanel`, `evoplayer`, `evotop`, `evotop-tui`, `evoctl`, and C desktop bridges), `~/.themes`, systemd units, companion repos (`evoplayer`, `evosync`, `evosnap`, `evotorrent`), and seeds missing private machine configs from `pass` when unlocked (`scripts/restore-private-config`). Machine-specific overrides live in gitignored `hosts/<host>/` (applied via `bash scripts/apply-host <host>`) and untracked `~/.config/bash/local`.

All native Blood terminal UIs (`evodash`, `evogit`, `evopanel`, `evoplayer`, and `evotop` daemon/CLI/TUI) live directly in this workspace and share `evotui/`, `ipc/`, and `sys/`. The headless music daemon and CLI remain in `~/Projects/evoplayer`. Screenshot capture lives in `~/Projects/evosnap`. The standalone BitTorrent engine lives in `~/Projects/evotorrent`.

To build and test the Blood workspace:

```bash
blood check
blood test
blood build --release --lto thin bar.main -o .build/evobar
blood build --release --lto thin overlays.main -o .build/evodesk
blood build --release --lto thin evodash.main -o .build/evodash
blood build --release --lto thin evogit.main -o .build/evogit
blood build --release --lto thin evopanel.main -o .build/evopanel
blood build --release --lto thin evoplayer.main -o .build/evoplayer
blood build --release --lto thin evotop.main -o .build/evotop
blood build --release --lto thin evotop_tui.main -o .build/evotop-tui
blood build --release --lto thin lock.main -o .build/evolock
blood build --release --lto thin evoctl.main -o .build/evoctl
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
blood test
evo system restart
journalctl --user -t evoshell -f
```

Plugin ids, IPC, and reload rules are in [AGENTS.md](AGENTS.md).
