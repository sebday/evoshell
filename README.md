# EvoShell

My personal Arch + Hyprland + Ghostty desktop shell, themes, dotfiles, machine bootstrapper (`.install/`), and native [Blood](https://github.com/anomalyco/blood) (`v0.0.26`) desktop apps — built for my own setup (and Elena's laptop in Windows mode), not a general-purpose product, leaning into that whenever it removes code or complexity.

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

### Rose Pink
[![screenshot](evoshell/themes/rose-pink/preview.png)](evoshell/themes/rose-pink/preview.png)

## Windows mode
[![screenshot](evoshell/themes/shared/screenshots/windows-mode.png)](evoshell/themes/shared/screenshots/windows-mode.png)

## Install

### Requirements

- [Blood](https://github.com/anomalyco/blood) `v0.0.26` on `PATH`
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

`scripts/link-dotfiles` atomically symlinks `.bashrc` and shared `.config/` directories (`hypr`, `bash`, `ghostty`, `fastfetch`, `imv`, `lazygit`, `mise`, `nano`, `yazi`, `mimeapps.list`, browser/Electron flags) into `$HOME`, plus the Sparrow launcher and desktop entry. `scripts/install` links `evoshell/` runtime helpers, the 3 unified Blood binaries (`.build/evo` multi-call CLI/TUIs/daemons, `.build/evod` unified bar/overlays/theme-HTTP/evosnap daemon, `.build/evolock` isolated lockscreen), the unified `.build/evo-dbus-bridge` C bridge, `~/.themes`, systemd units (`evoshell`, `evod`, `evosync`), companion standalone repos (`evosync`, `evotorrent`), and seeds missing private machine configs from `pass` when unlocked (`scripts/restore-private-config`). Machine-specific overrides live in gitignored `hosts/<host>/` (applied via `bash scripts/apply-host <host>`) and untracked `~/.config/bash/local`.

All native Blood terminal UIs (`evodash`, `evopanel`, `evorun`, `evoplayer` TUI + music daemon, `evotop`, `evosec`, `evotheme`, `evocollect`, `evoctl`) and GPU surfaces (`bar`, `overlays`, `evosnap`, `lock`) live directly in this workspace and share `feeds/`, `evotui/`, `theme/`, `wl_proto/`, `config/`, `ipc/`, `proc/`, and `sys/`. UI design tokens and verification gates are defined in [docs/HIG.md](docs/HIG.md).

### Standalone Companion Daemons (branch `blood`)

| Repo | Path | Role |
| --- | --- | --- |
| [`evosync`](https://github.com/sebday/evosync) | `~/Projects/evosync` | Native two-way Google Drive sync daemon (`evosync serve`) & CLI |
| [`evotorrent`](https://github.com/sebday/evotorrent) | `~/Projects/evotorrent` | Standalone BitTorrent daemon (`evotorrent serve`) & CLI (auto-closes on completion, no seeding) |

To verify and build the Blood workspace:

```bash
unset BLOOD_CC
scripts/verify-all                                    # check, test, lint, and dead-code across evoshell, evosync, evotorrent

blood build --release --lto thin evo.main -o .build/evo.tmp && mv -f .build/evo.tmp .build/evo
blood build --release --lto thin evod.main -o .build/evod.tmp && mv -f .build/evod.tmp .build/evod
blood build --release --lto thin lock.main -o .build/evolock.tmp && mv -f .build/evolock.tmp .build/evolock
```

## Configuration

`EVOSHELL_ROOT` is `evoshell/` in this checkout, recorded in `~/.config/evoshell/environment`. Personal defaults are hardcoded in Blood; only real per-machine/profile overrides live on disk.

| Layer | Path | Contents |
|-------|------|----------|
| Host | `$EVOSHELL_CONFIG/host.json` (`~/.config/evoshell/host.json`) | Per-machine/profile overrides (`windowMode`, `font`, looks, bar placement/order, notifications, Shopify) |
| State | `$EVOSHELL_STATE/` (`~/.local/state/evoshell`) | Compiled `theme.json`, wallpaper, notification history, weather location |
| Cache | `$EVOSHELL_CACHE/` (`~/.cache/evoshell`) | Dashboard data cache, `libwebp` wallpaper cache, chart history |
| Secrets | `pass` | API tokens under `evoshell/` and `apps/` |

`evo looks` edits `host.json`. Hyprland loads `~/.config/hypr-local/monitors.lua` when that file exists. Do not put tokens in JSON.

## Dev

```bash
scripts/verify-all
evo system restart
journalctl --user -u evod.service -f
```

Plugin ids, IPC, and reload rules are in [AGENTS.md](AGENTS.md); UI tokens and layout gates are in [docs/HIG.md](docs/HIG.md).
