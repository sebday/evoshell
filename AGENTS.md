# Agent guide

Native Blood (`0.0.26`) Hyprland desktop shell, TUIs, C bridges, themes, and Arch dotfiles. Zero Quickshell. Per-host overrides live in gitignored `hosts/`; secrets live in `pass` (`evoshell/`).

> **UI changes:** Read [docs/HIG.md](docs/HIG.md) before modifying any UI (`bar/`, `overlays/`, `lock/`, `theme/`, `evotui/`, `evopanel/`, `evorun/`, `evodash/`, `evoplayer/`, `evotop/tui/`). Use canonical tokens/primitives, fit panels to content, avoid full-row background fills, decorative leading arrows, and redundant footer help lines.

## Manifesto

EvoShell is a personal desktop shell, not a general-purpose product. It is built for Seb's Arch + Hyprland + Ghostty setup (and Elena's laptop in Windows mode) — nothing else.

- **Hardcode over configure**: If a preference rarely changes, bake it into code and skip the settings UI or JSON knob.
- **Specialize to simplify**: Assume Arch, Hyprland, Ghostty, and Blood. Do not add abstraction layers, portability shims, or fallbacks for environments we don't run.
- **Fast and native**: Prefer direct Blood + minimal C bridges over Wayland, `/proc`, and Linux APIs instead of shell glue.
- **Delete aggressively**: No dead flags, legacy compat, or "just in case" code — remove unused features cleanly.
- **One palette, everywhere**: Every surface (bar, overlays, TUIs, terminal, GTK, browser, Obsidian) flows from the live `theme.json`.
- **Personal defaults, private secrets**: Opinionated personal defaults belong in git; tokens and machine overrides stay in `pass` and gitignored `hosts/`.

## Workspace

- **Shared libs**: `theme/` (GPU tokens/primitives), `evotui/` (TUI palette/fieldset/widgets), `config/` (`host.json` + paths/util), `feeds/` (shared calendar, weather, radar parsers), `wl_proto/` (shared Wayland capture protocols), `ipc/`, `proc/`, `sys/`
- **Unified GPU daemon (`evod` -> `.build/evod`)**: `evod/` combines `bar/` (split into `layout_seb.blood` & `layout_elena.blood`), `overlays/` (OSD, notifications, wallpaper, live multi-monitor wipe, push state bus), `evotheme` HTTP server, and `evosnap/` (via `evosnap` symlink or `evod snap`)
- **Isolated lockscreen (`evolock` -> `.build/evolock`)**: `lock/`
- **Unified C bridge (`evo-dbus-bridge` -> `.build/evo-dbus-bridge`)**: `bridges/` (single process running notify, polkit, tray, clip, and idle bridges)
- **Unified CLI & TUIs (`evo` -> `.build/evo`)**: `evo/` multi-call binary (zero wgpu/Vulkan deps) routing `evoctl/`, `evodash/`, `evopanel/`, `evorun/`, `evoplayer/` (TUI), `player/` (music daemon/CLI/MPRIS), `evotop/`, `evotheme/`, `evocollect/`, and `evosec/` via both `evo <subcmd>` and `argv[0]` symlinks
- **Assets & dotfiles**: `evoshell/` (themes, units, helper scripts), `.config/` (Hyprland, Ghostty, Yazi, mimeapps), `.install/`, `scripts/`

Paths (`EVOSHELL_{ROOT,LIB,BIN,CONFIG,STATE,CACHE}`) resolve in [evoshell/bin/evo-paths-lib](evoshell/bin/evo-paths-lib) and [config/lib.blood](config/lib.blood). Per-host overrides live in `~/.config/evoshell/host.json` (parsed in [config/host.blood](config/host.blood)). Secrets resolve natively via `pass` in `evocollect/util.blood` (and [evoshell/bin/evo-secrets-lib](evoshell/bin/evo-secrets-lib) for shell helpers).

## Build, Test, IPC & Reload

```bash
unset BLOOD_CC
blood check --all-errors
blood test
blood lint --no-color          # `--fix` applies safe mechanical fixes
blood lint --dead --no-color
scripts/verify-all             # Run all four gates across all 3 Blood repos (evoshell, evosync, evotorrent)

# Atomic release builds (3 Blood binaries + 1 C bridge):
blood build --release --lto thin evo.main -o .build/evo.tmp && mv -f .build/evo.tmp .build/evo
blood build --release --lto thin evod.main -o .build/evod.tmp && mv -f .build/evod.tmp .build/evod
blood build --release --lto thin lock.main -o .build/evolock.tmp && mv -f .build/evolock.tmp .build/evolock
```

| Change | Action |
| --- | --- |
| `bar/`, `overlays/`, `evod/`, `evosnap/`, `theme/`, `wl_proto/` | Rebuild `evod.main`, `systemctl --user restart evod.service` |
| `bridges/` | Rebuild `.build/evo-dbus-bridge`, `systemctl --user restart evod.service` |
| `lock/` | Rebuild `lock.main` -> `.build/evolock` |
| `evo/`, `evoctl/`, `evocollect/`, `evotheme/`, `evosec/`, `player/`, `evotop/`, `evodash/`, `evopanel/`, `evorun/`, `evoplayer/`, `evotui/`, `feeds/`, `config/` | Rebuild `evo.main` -> `.build/evo` (restart `evod.service` if `evotheme`/`config`/`feeds` changed) |
| `host.json`, `theme.json` | Live (watched) |
| `.config/hypr/` | `hyprctl reload` |

Runtime CLI:
```bash
evo ipc shell ping|status|reloadConfig|theme next|prev|wallpaper next|prev|screenshot <path.png> [bar|osd|notify]|summon|hide|toggle <panel> [json]
evo notify send -a <app> [-u low|normal|critical] [-t ms] "Headline" "Body"
evo clip ping|copy [-n] [-t MIME] [text]|paste|list [N]|select <id>|preview <id>|delete <id>|clear
evo system restart
```

## Operational Gotchas

- **`unset BLOOD_CC` before `--lto thin`**: Blood `0.0.26` rejects `--lto thin` if `BLOOD_CC` doesn't match `clang*`. Never leave `.blood/` directories in repos.
- **Purity, size & test gates**: `config/purity_tests.blood` enforces `<= 800` lines/file, auto-discovered pure views, and domain-named files (no numbered `*_2.blood` / `*_2_tests.blood` chops). Split files by feature/responsibility; test files end with `_tests.blood` (e.g. `layout_tests.blood`). Use `std.r#test.TempDir` instead of hardcoded `/tmp/...` paths in tests. Keep `blood lint` (`lexicon: true`) and `blood lint --dead` at `0` findings.
- **Screenshots (zero `grim`)**: GPU windows via `evo ipc shell screenshot /tmp/shot.png [bar|osd|notify]`; full monitor via `evosnap -f -s -o /tmp/screen.png` (`-m <monitor>`).
- **Native notify & clip**: Always use `evo notify send` and `evo clip` (never `notify-send`, `wl-copy`, `wl-paste --watch`, or `cliphist`).
- **Systemd symlinked units**: Never run `systemctl --user reenable` on symlinked units (it deletes the symlink). Remove stale `wants/` links manually, then `daemon-reload` + `enable`. Graphical units belong in `WantedBy=graphical-session.target`.
- **Git & GitHub**: All 6 Blood repos use branch `blood` (not `main`). Never push without user confirmation. For `gh`, pass `GH_TOKEN="$(pass show evoshell/github/gh-token | head -n 1)"` (never print it) and use SSH remotes (`git@github.com:sebday/...`).
- **Laptop deploy**: `scripts/evolaptop` builds locally and deploys binaries/bridges over SSH.
- **Secrets & monitors**: Never commit `pass` secrets; per-machine monitors live in `~/.config/hypr-local/monitors.lua`.

## Privilege Escalation

Never run `sudo` without a TTY.
- **Local (`shed`)**: use the `evodesk` polkit prompt (`evo-polkit-bridge`), one `pkexec` at a time:
```bash
cmd=(/usr/bin/true)
evo ipc evo.sys.polkit expect "${cmd[*]}" "Reason shown in prompt"
pkexec --disable-internal-agent "${cmd[@]}"
```
- **Remote (`laptop`, `pie`, `zotac`)**: use `evoshell/bin/evo-remote-sudo`, which opens the native `evopanel` `Authenticate` popup on `shed` (showing host, reason, and command) and pipes the password straight to remote `sudo -S` over SSH without exposing it:
```bash
evoshell/bin/evo-remote-sudo laptop "Reason shown in prompt" -- bash /tmp/script.sh
```

## Companion Repos (all branch `blood`)

| Repo | Path | Role |
| --- | --- | --- |
| `evosync` | `~/Projects/evosync` | Native two-way Google Drive sync daemon & CLI (`evosync.service`) |
| `evotorrent` | `~/Projects/evotorrent` | Standalone BitTorrent daemon & CLI (`evotorrent.service`, auto-closes on completion, no seeding) |
