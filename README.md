# Project-Orderflow

C++20 Nasdaq ITCH parser and passive NVDA order-book replay.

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
