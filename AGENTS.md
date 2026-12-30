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

- **Shared libs**: `theme/` (GPU tokens/primitives), `evotui/` (TUI palette/fieldset/widgets), `config/`, `ipc/`, `proc/`, `sys/`
- **GPU daemons**: `bar/` (`evobar`), `overlays/` (`evodesk`), `lock/` (`evolock`), `bridges/` (C bridges spawned by `evodesk`: clip, idle, notify, polkit, tray)
- **CLI & TUIs**: `evoctl/` (`evo`/`evoctl`), `evocollect/` (dashboard & widget collectors), `evotheme/` (theme/font/wallpaper CLI & `evotheme.service`), `evopanel/`, `evorun/`, `evodash/`, `evoplayer/` (TUI), `evotop/` (`evotop` daemon/CLI/TUI)
- **Assets & dotfiles**: `evoshell/` (themes, units, helper scripts), `.config/` (Hyprland, Ghostty, Yazi, mimeapps), `.install/`, `scripts/`

Paths (`EVOSHELL_{ROOT,LIB,BIN,CONFIG,STATE,CACHE}`) resolve in [evoshell/bin/evo-paths-lib](evoshell/bin/evo-paths-lib) and [config/lib.blood](config/lib.blood). Secrets resolve natively via `pass` in `evocollect/util.blood` (and [evoshell/bin/evo-secrets-lib](evoshell/bin/evo-secrets-lib) for shell helpers).

## Build, Test, IPC & Reload

```bash
unset BLOOD_CC
blood check --all-errors
blood test
blood lint --no-color          # `--fix` applies safe mechanical fixes
blood lint --dead --no-color
scripts/verify-all             # Run all four gates across all 6 Blood repos

# Atomic release builds (never overwrite running binaries in place):
# Targets: bar.main->evobar, overlays.main->evodesk, evoctl.main->evoctl,
# evocollect.main->evocollect, evotheme.main->evotheme,
# evodash.main->evodash, evopanel.main->evopanel, evorun.main->evorun,
# evoplayer.main->evoplayer, evotop.main->evotop, lock.main->evolock
blood build --release --lto thin <entry> -o .build/<bin>.tmp && mv -f .build/<bin>.tmp .build/<bin>
```

| Change | Action |
| --- | --- |
| `bar/`, `theme/` | Rebuild `bar.main`, `systemctl --user restart evobar.service` |
| `overlays/`, `theme/`, `bridges/` | Rebuild `overlays.main` / bridge, `systemctl --user restart evodesk.service` |
| `evoctl/` | Rebuild `evoctl.main` (`~/.local/bin/{evo,evoctl}` symlink here) |
| `evocollect/` | Rebuild `evocollect.main` (`~/.local/bin/evocollect` symlinks here) |
| `evotheme/` | Rebuild `evotheme.main`, `systemctl --user restart evotheme.service` |
| `evotop/` | Rebuild `evotop.main`, `evotop restart` |
| `evodash/`, `evopanel/`, `evorun/`, `evoplayer/`, `evotui/` | Rebuild affected binary and reopen window |
| `shell.json`, `theme.json`, `hypr-looks.json` | Live (watched) |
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
| `evoplayer` | `~/Projects/evoplayer` | Headless music daemon (`evoplayer serve`), CLI, DSP/EQ, MPRIS (TUI in `evoshell/evoplayer/`) |
| `evosnap` | `~/Projects/evosnap` | Native Wayland Hyprland screenshot overlay & CLI (`PRINT` / `Super+Shift+S`, zero `grim`) |
| `evosync` | `~/Projects/evosync` | Native two-way Google Drive sync daemon & CLI (`evosync.service`) |
| `evotorrent` | `~/Projects/evotorrent` | Standalone BitTorrent daemon & CLI (`evotorrent.service`, auto-closes on completion, no seeding) |
| `evosec` | `~/Projects/evosec` | Security/host audit collector & Telegram digest CLI |
