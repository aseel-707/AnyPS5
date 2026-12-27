# Diagnosis tools

Four Python tools in `tools/` for game tests on the owner's PC, added by Gemini (#356, #358). They only read logs, screenshots and captures and run builds or replays. They never change the emulator. Use them instead of writing a new script for each run. Every game test uses `experiment_runner.py` and records its results with `experiment_log.py`, so runs can be compared later.

Keep game images, captures, logs and the JSONL log on the PC. Never commit them. Post only the numbers, or the `experiment_log.py summary` output, on issue 176 or the PR. The paths below are placeholders.

## Extract game files without mounting an image

For [#361](https://github.com/aseel-707/AnyPS5/issues/361), use Python 3.9+ to copy a trusted raw exFAT volume starting at byte zero or an unencrypted ZIP archive to a new folder. The parent directory must exist. Allow enough space for the full unpacked tree. The tool detects the format from the contents, preserves nested folders and refuses existing destinations. It does not decrypt, convert or run the files.

~~~powershell
python tools/extract_game.py "D:\Games\title.exfat" "D:\Games\title-files"
python tools/extract_game.py "D:\Games\backup.zip" "D:\Games\backup-files"
~~~

## experiment_runner.py: fair A/B runs and import-limit sweeps

Builds through `agent_build.ps1`, warms the shader cache, then alternates arm A and arm B. It stops at the memory guard (`--guard-mib`, default 24576 MiB, the owner's choice for the 32 GB PC) or when `COMMIT_HEAD` falls below 1024 MiB. Mode `import-sweep` tries several host-import limits (`--import-limits-gb`, default `5,6,8`). It takes the same one-agent lock as the other tools.

```text
python tools/experiment_runner.py --name pr-341-ab --game-dir <game> --libs-backup <backup> --base-libs <libs> --driver-a <main build> --driver-b <pr build> --cache-dir-a <cache a> --cache-dir-b <cache b> --out-root <runs> --log <experiments.jsonl> --prs 341 --repeats 2
```

## experiment_log.py: one record per run

`import-run` reads a run folder (`videoout.jsonl`, `memory.csv`, `err.log`) and appends one JSON line. `append` adds a record by hand. `summary` prints the records as Markdown for issue 176.

```text
python tools/experiment_log.py import-run --log <experiments.jsonl> --run-dir <run folder> --commit <sha> --prs 341
python tools/experiment_log.py summary --log <experiments.jsonl> --last 6
```

## screenshot_metrics.py: picture checks as numbers

Compares a candidate screenshot, or a whole run folder, with a reference. It reports dark-region, background and line metrics as numbers and makes no judgment itself. Use it to check fixes like the hand patch or the cave background without anyone looking at every picture.

```text
python tools/screenshot_metrics.py --candidate-run <run folder> --ref-run <reference run folder> --json
```

## bad_draw_finder.py: find the draw or shader behind a bad picture

Replays a saved AGC frame capture with `agc_frame_replay` and bisects shaders or draw calls until the `screenshot_metrics.py` metric recovers. It stops at the memory guard (`--limit-mib`, default 17500). Captures saved before 2026-12-27 use an older format, so take a new menu capture first.

```text
python tools/bad_draw_finder.py --capture <capture folder> --replay-exe <agc_frame_replay.exe> --ref <good screenshot> --mode shader --json-out <result.json>
```
