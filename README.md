# Project-Orderflow

C++20 Nasdaq ITCH parser and passive NVDA order-book replay.

Headers in `lib/` and implementations in `src/` use matching module folders:

- `parser/`: framing, field decoding, message types, and the application entry point.
- `replay/`: order-book state, snapshots, shared playback clock, and producer worker.
- `analytics/`: pressure calculation, bounded pressure history, and producer-side order flow.
- `terminal/`: text previews and the interactive terminal dashboard.
- `viewer/`: the graphical consumer window and interactive price-level chart.

Configure and build with Ninja and GCC (requires the sibling `../clob-engine` checkout):

```powershell
cmake -S . -B build-ninja -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release
cmake --build build-ninja --target itch_parser
```

Watch the order book at full parsing speed:

```powershell
.\build-ninja\itch_parser.exe --display .\data\S101819-v50.txt
```

Replay earlier records fast, then watch from 09:30 at 100x:

```powershell
.\build-ninja\itch_parser.exe --display --speed 100 --start 09:30:00 .\data\S101819-v50.txt
```

Controls: **Space** pauses/resumes, **+/-** changes speed, **f** selects fast mode,
and **q** quits. The default view shows five price levels per side; use
`--levels N` and `--refresh N` to adjust depth and refresh rate.

Input must already be decompressed; `.txt` contains binary records. Omit
`--display` for the original text previews and summary. Redirected dashboard
output contains only initial and final plain-text snapshots.

See [the parser guide](docs/parser.md) for architecture, message layouts,
replay validation, terminal implementation, and test commands.

The optional graphical viewer uses a producer replay thread and a consumer window:

```powershell
cmake -S . -B build-ninja -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release -DBUILD_VIEWER=ON
cmake --build build-ninja --target itch_viewer --parallel 4
.\build-ninja\itch_viewer.exe .\data\S101819-v50.txt --speed 100 --start 09:30:00
```

The first GUI configuration downloads pinned GLFW, Dear ImGui, and ImPlot sources
into the build directory. Use **Fit entire book** for all levels, or center on the
spread and zoom/pan. Pause, speed, restart, and stop controls stay responsive while
the worker parses. See [the graphical viewer guide](docs/visualizer.md) for thread
ownership, immutable snapshots, controls, dependencies, and verification.

The graphical consumer also shows top-five-level order-book pressure:
`(bid shares - ask shares) / (bid shares + ask shares)`. Positive values indicate
more displayed bid shares; negative values indicate more displayed ask shares.
The independent calculation lives in `analytics/order_book_pressure.hpp` and its
matching source file. See [the pressure explanation](docs/visualizer.md#order-book-pressure).

The pressure-history chart records new consumed snapshots against replay time.
It retains up to 3,600 samples, supports a following time window, zoom/pan, and
**Fit retained**, and resets on replay restart. Empty-book readings create gaps.
See [the history explanation](docs/visualizer.md#pressure-history).

The sidebar also shows added, cancelled, executed, and replacement shares by
resting side over the last 10 seconds of replay time. These totals are accumulated
from every committed NVDA update in the producer, independently of display refresh.
See [the order-flow explanation](docs/visualizer.md#order-flow-measurements).
