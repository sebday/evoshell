# Web Themes

Brave extension bundled in EvoShell that restyles sites with the live desktop palette.

- `evotheme` writes `colors.css`, `theme.json`, and `revision` directly into this folder on every theme switch (from the same canonical palette as `$EVOSHELL_STATE/theme.json`).
- `.config/brave-flags.conf` loads this folder via `--load-extension=/home/seb/Projects/evoshell/webthemes,...`.
- Run `./setup` after adding or overriding a site package under `sites/<id>/` or `~/.config/webthemes/sites/<id>/`.
