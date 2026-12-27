# Diagnosis tools

Four Python tools in `tools/` for game tests on the owner's PC, added by Gemini (#356, #358). They only read logs, screenshots and captures and run builds or replays. They never change the emulator. Use them instead of writing a new script for each run. Every game test uses `experiment_runner.py` and records its results with `experiment_log.py`, so runs can be compared later.

Keep game images, captures, logs and the JSONL log on the PC. Never commit them. Post only the numbers, or the `experiment_log.py summary` output, on issue 176 or the PR. The paths below are placeholders.

## Extract game files without mounting an image

For [#361](https://github.com/aseel-707/AnyPS5/issues/361), use Python 3.9+ with python on PATH. On Windows, drop one trusted file onto tools/extract_game.cmd. Keep every part in the same folder. The tool creates a sibling folder ending in -extracted and adds a number if needed. Run in a terminal to see the game folders, ELF signature, module folders, title ID and content version when available.

~~~powershell
python tools/extract_game.py "D:\Games\backup.7z.001"
python tools/extract_game.py "D:\Games\title.exfat" "D:\Games\title-files"
python tools/extract_game.py "D:\Games\title.part01.rar" --single-layer
~~~

| Input | Handling |
|---|---|
| Raw exFAT, ZIP, TAR, GZ, BZ2, XZ | Python and the existing exFAT reader. Raw volumes must begin at byte zero. |
| Numbered files such as .001 and .002 | Select any part. The tool joins contiguous parts in a temporary folder and checks the resulting format. Gaps are errors. A missing final part may only be detectable by the inner format. |
| 7Z, RAR including partNN.rar, ZST, ISO, UDF, FAT and NTFS | Install 7-Zip in its standard Windows location. Python validates member paths and writes the data streamed by 7-Zip. NTFS and UDF have signature tests only. |
| IMG and BIN | The contents determine the format. Arbitrary binaries and partition tables are unsupported. |
| CNT and FIH packages | Only readable param.json, icon0.png and a raw exFAT payload at the FIH image offset are supported. Where the header allows it the tool reports base game, update or DLC. It never merges packages. Tests use synthetic headers. |

Use only trusted dumps. Allow space for the unpacked contents, nested containers and temporary joined file. Extraction stops expanding archives in folders containing eboot.bin and their descendants. Use --single-layer to keep all inner archives intact. An explicit destination must be new and its parent must exist. Errors trigger cleanup of the new output tree. The tool does not decrypt, convert or launch files. Finding eboot.bin does not establish completeness or playability.

Package layout references are the [CNT and FIH header and entry table reader](https://github.com/SvenGDK/LibProsperoPKG/blob/748eabf1b7d17819528cabf367d8e27109d8fce3/src/LibProsperoPkg/PKG/ProsperoPkgReader.cs), [field offsets and entry IDs](https://github.com/SvenGDK/LibProsperoPKG/blob/748eabf1b7d17819528cabf367d8e27109d8fce3/src/LibProsperoPkg/PKG/ProsperoPkgEnums.cs), [content types](https://github.com/SvenGDK/LibProsperoPKG/blob/748eabf1b7d17819528cabf367d8e27109d8fce3/src/LibProsperoPkg/PKG/ProsperoPkgBuilder.cs) and [patch flags](https://github.com/SvenGDK/LibProsperoPKG/blob/748eabf1b7d17819528cabf367d8e27109d8fce3/src/LibProsperoPkg/PKG/ProsperoCntEnums.cs). Run python tools/tests/test_extract_game.py with 7-Zip installed for the extraction suite.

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
