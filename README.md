# Project-Orderflow

Consumes the C++20 `clob` library from a sibling `../clob-engine` checkout.
CMake propagates its public headers and C++20 requirement to `my_app`.
Benchmarks and their dependency download are disabled.

Install CMake, Ninja, and a C++20 compiler, then run from this directory:

```powershell
.\scripts\test.ps1
```

If your PowerShell execution policy blocks local scripts, use this process-only override:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1
```

The script uses Ninja and `g++`, builds `my_app` in `build-ninja`, and runs
the integration check through CTest. Checks stay active in Release builds.
They cover crossing and non-crossing orders, resting execution prices, FIFO,
partial fills, cancellation, duplicate IDs, and matching in both directions.
This is a small integration check, not an exhaustive engine test suite.

To use another compiler, choose a fresh build directory:

```powershell
.\scripts\test.ps1 -Compiler clang++ -BuildDirectory build-clang
```

Equivalent commands:

```powershell
cmake -S . -B build-ninja -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release
cmake --build build-ninja --target my_app
ctest --test-dir build-ninja --output-on-failure -R '^clob_integration$' --no-tests=error
.\build-ninja\my_app.exe
```

For a different dependency location, pass
`-DCLOB_ENGINE_SOURCE_DIR=C:/path/to/clob-engine` when configuring CMake.
