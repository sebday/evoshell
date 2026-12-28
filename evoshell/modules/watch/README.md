# Watch

EvoShell panel for TV and Films stored under `$WATCH_ROOT` (default `/mnt/external/Videos`).

The panel lists `TV` and `Films`, stripping video extensions and grouping multi-season folders automatically. Selecting a film or episode opens it in `mpv`; right-clicking or pressing `o` on a TV folder queues the folder in `mpv`.

## Collector

```bash
evocollect watch list
evocollect watch play 'Videos/TV/Show/episode.mkv'
evocollect watch play-folder 'Videos/TV/Show'
```
