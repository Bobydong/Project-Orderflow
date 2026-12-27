param(
    [string]$BuildDirectory = "build-ninja",
    [string]$Compiler = "g++"
)

$ErrorActionPreference = "Stop"
$projectRoot = Split-Path -Parent $PSScriptRoot
$buildPath = if ([System.IO.Path]::IsPathRooted($BuildDirectory)) {
    $BuildDirectory
} else {
    Join-Path $projectRoot $BuildDirectory
}

& cmake -S $projectRoot -B $buildPath -G Ninja "-DCMAKE_CXX_COMPILER=$Compiler" -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed ($LASTEXITCODE)." }

& cmake --build $buildPath --target my_app
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)." }

# Run the integration test only; upstream test executables are excluded from this build.
& ctest --test-dir $buildPath --output-on-failure -R '^clob_integration$' --no-tests=error
if ($LASTEXITCODE -ne 0) { throw "Integration test failed ($LASTEXITCODE)." }
