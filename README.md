**English** | [Português (Brasil)](docs/translations/pt-BR/README.md) | [Español](docs/translations/es/README.md) | [Català](docs/translations/ca/README.md) | [Français](docs/translations/fr/README.md) | [Italiano](docs/translations/it/README.md) | [简体中文](docs/translations/zh-CN/README.md) | [Русский](docs/translations/ru/README.md) | [Bahasa Indonesia](docs/translations/id/README.md) | [Polski](docs/translations/pl/README.md) | [日本語](docs/translations/ja/README.md) | [தமிழ்](docs/translations/ta/README.md) | [العربية](docs/translations/ar/README.md) | [Ελληνικά](docs/translations/el/README.md) | [Türkçe](docs/translations/tr/README.md) | [עברית](docs/translations/he/README.md) | [Deutsch](docs/translations/de/README.md) | [Română](docs/translations/ro/README.md)

# About

Tool for automatic executables porting to Linux and Windows.

[**Web converter**](https://boykopovar.github.io/AnyPS5/) - files stay on your device.

Includes a [relinker](core/relinker) that converts executable to the target system's native format and implementations of [system prx libraries](core/libs/prx) suitable for dynamic linking. No emulation or separate runtime process.

[**Discord**](https://discord.gg/x9naWVzC6A), [Usage](docs/user/USAGE.md), [Build instructions](docs/dev/BUILD.md), [Architecture](docs/dev/ARCHITECTURE.md), [Technical debt of the project](docs/dev/TechnicalDebt.md), [code style conventions](docs/dev/CONVENTIONS.md), [contributing](CONTRIBUTING.md)

[**Project's directions**](docs/dev/ProjectDirection.md): [GPU backend comparison](https://github.com/boykopovar/AnyPS5/discussions/32098), testing...

## Status

| Fork ([`aseel-707/AnyPS5`](https://aseel-707.github.io/AnyPS5/progress.html)) | Upstream ([`boykopovar/AnyPS5`](https://boykopovar.github.io/AnyPS5/progress.html)) |
| --- | --- |
| [![fork libraries](https://aseel-707.github.io/AnyPS5/badge-libraries.svg)](https://aseel-707.github.io/AnyPS5/progress.html) [![fork RDNA2 reference shader forms decoded](https://aseel-707.github.io/AnyPS5/badge-shaders.svg)](https://aseel-707.github.io/AnyPS5/progress.html) [![fork gfx1013 reference shader forms decoded](https://aseel-707.github.io/AnyPS5/badge-shaders-gfx1013.svg)](https://aseel-707.github.io/AnyPS5/progress.html) [![fork implemented in 7 days](https://aseel-707.github.io/AnyPS5/badge-week.svg)](https://aseel-707.github.io/AnyPS5/history.html) | [![libraries](https://boykopovar.github.io/AnyPS5/badge-libraries.svg)](https://boykopovar.github.io/AnyPS5/progress.html) [![RDNA2 reference shader forms decoded](https://boykopovar.github.io/AnyPS5/badge-shaders.svg)](https://boykopovar.github.io/AnyPS5/progress.html) [![gfx1013 reference shader forms decoded](https://boykopovar.github.io/AnyPS5/badge-shaders-gfx1013.svg)](https://boykopovar.github.io/AnyPS5/progress.html) [![implemented in 7 days](https://boykopovar.github.io/AnyPS5/badge-week.svg)](https://boykopovar.github.io/AnyPS5/history.html) |
| [![fork progress map](https://aseel-707.github.io/AnyPS5/progress.svg)](https://aseel-707.github.io/AnyPS5/progress.html) | [![progress map](https://boykopovar.github.io/AnyPS5/progress.svg)](https://boykopovar.github.io/AnyPS5/progress.html) |
| [Fork dashboard](https://aseel-707.github.io/AnyPS5/progress.html) · [Fork progress history](https://aseel-707.github.io/AnyPS5/history.html) | [Upstream dashboard](https://boykopovar.github.io/AnyPS5/progress.html) · [Upstream progress history](https://boykopovar.github.io/AnyPS5/history.html) |

<sub>\* System libraries: percentage of the functions known to the project so far (declared in [core/libs/prx](core/libs/prx)), not of every PS5 system function. The total grows as more functions are declared.</sub>

### Progress breakdown (upstream vs. fork)

The badges above track the live Pages dashboards for both [`aseel-707/AnyPS5`](https://aseel-707.github.io/AnyPS5/progress.html) and upstream [`boykopovar/AnyPS5`](https://boykopovar.github.io/AnyPS5/progress.html). The table below separates upstream progress at the latest upstream sync commit ([`c9a85725ef`](https://github.com/boykopovar/AnyPS5/commit/c9a85725efebe30d1c84a107f6f0c07886e1d55b), merged in `db08f435e7`) from the additional progress committed on [`aseel-707/AnyPS5:main`](https://github.com/aseel-707/AnyPS5), measured with [`tools/progress.py`](tools/progress.py) (`python3 -I tools/progress.py --json`):

| Metric | Upstream (`boykopovar/AnyPS5` @ `c9a85725ef`) | Fork delta (`aseel-707/AnyPS5`) | Combined total (`aseel-707/AnyPS5:main`) |
| --- | ---: | ---: | ---: |
| PRX libraries | 20,487 / 40,074 (51.12%) | +10 functions (+0.03%) | 20,497 / 40,074 (51.15%) |
| Shaders (RDNA2 opcodes) | 1,166 / 1,166 (100.00%) | +0 (+0.00%) | 1,166 / 1,166 (100.00%) |
| Combined (PRX + shaders) | 21,653 / 41,240 (52.50%) | +10 functions (+0.03%) | 21,663 / 41,240 (52.53%) |
| 100%-complete PRX modules | 92 / 349 non-empty (414 total) | +1 newly 100% | 93 / 349 non-empty (414 total) |

- **Fork function delta on `main`**: +9 implemented exports in [`libc`](core/libs/prx/libc) (2,048 / 2,060 [99.42%] → 2,057 / 2,060 [99.85%]) and +1 implemented export in [`libSceHidControl`](core/libs/prx/libSceHidControl) (81 / 82 [98.78%] → 82 / 82 [100.00%], now 100% complete).
- **Shader ISA reference forms**: 1,460 / 1,460 (100.00%) AMD RDNA 2 reference forms decoded and translated; 1,484 / 1,560 (95.13%) LLVM `gfx1013` reference forms decoded and translated (unchanged from upstream `c9a85725ef`).
- **Refreshing these numbers**:

```sh
git worktree add --detach /tmp/anyps5-upstream c9a85725ef
python3 -I tools/progress.py --root /tmp/anyps5-upstream --json > /tmp/progress-upstream.json
python3 -I tools/progress.py --json > /tmp/progress-head.json
python3 -I tools/progress.py --compare /tmp/progress-upstream.json /tmp/progress-head.json
git worktree remove /tmp/anyps5-upstream
```

Unsupported or unexpected states throw a C++ exception, usually `std::runtime_error`. An exception that nothing catches prints its `what()` to stderr and ends the process.

The [shader recompiler](core/shader/recompiler/Recompiler.cpp) successfully produces SPIR-V (validated via [Spirv-Tools](3rdparty/SPIRV-Tools) when built with `ANYPS5_ENABLE_SPIRV_TOOLS`).

The relinker-only build runs also on macOS, including Apple silicon.

## Compatibility

Per-game status and test reports live in the [Game bring-up](https://github.com/boykopovar/AnyPS5/discussions/categories/game-bring-up) discussions (one thread per title) and on the website [anyps5.gg](https://anyps5.gg).

## Running tests

The [relinker tests](docs/dev/BUILD.md#relinker-only) do not require submodules or a GPU.
From the repository root, run:

```sh
cmake -S . -B build-relinker -G Ninja -DCMAKE_BUILD_TYPE=Release -DANYPS5_RELINKER_ONLY=ON -DBUILD_TESTING=ON
cmake --build build-relinker
ctest --test-dir build-relinker --output-on-failure
```

For the full test suite, see [Build and test](CONTRIBUTING.md#build-and-test).

## AnyPS5 Diagnostics

Inspect run reports and performance traces locally with Python 3.10 or newer. From the repository root,
try the included report without building AnyPS5 or running a game.

```sh
python tools/diagnostics.py summary docs/run-report-fixtures/stop-missing-function.json --json
```

The sample records an abort before the first frame. To inspect it visually, run
`python tools/diagnostics.py gui` and choose **Open file**. Only the GUI needs Tkinter and a display.
See the [diagnostics guide](docs/dev/TRACING.md#anyps5-diagnostics) for the walkthrough,
automation examples and capture instructions.

## Input mapping

SDL-mapped game controllers are supported, including analog sticks and triggers. Keyboard and mouse controls can be configured with an `anyps5-input.ini` file. See [input mapping](docs/user/INPUT_MAPPING.md) for the supported devices and configuration format.

## Disclaimer

This project is intended for interoperability, research, preservation, and compatibility purposes. It does not include, distribute, or require copyrighted software, firmware, cryptographic keys, or proprietary libraries. Users are responsible for ensuring that any binaries used with this project are obtained and used in accordance with applicable laws and their respective license terms.

AnyPS5 is an independent project and is not affiliated with, authorized or endorsed by Sony Interactive Entertainment. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment Inc.

## License

This project is licensed under the GNU General Public License version 2 only.
