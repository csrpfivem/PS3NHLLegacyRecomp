# pgo_gen.ps1 -port <port dir> : [#406/#408] make <port>\nhl\build_pgo = the instrumented (IR counters) build
param([string]$port)
$f = "$port\nhl\port\CMakeLists.txt"
$t = [IO.File]::ReadAllText($f)
if ($t.Contains('add_compile_options(-fprofile-instr-generate)')) {
    $b = "$port\runs\before_408"; New-Item -ItemType Directory -Force $b | Out-Null; Copy-Item $f $b -Force
    [IO.File]::WriteAllText($f, $t.Replace('add_compile_options(-fprofile-instr-generate)', "# [#406] IR-level counters; -fprofile-instr-use= reads both kinds`n    add_compile_options(-fprofile-generate)"))
}
$a = @()
foreach ($l in Get-Content "$port\nhl\build\CMakeCache.txt") {
    if ($l -match '^(NHL_(?!PGO)[A-Z0-9_]+|PS3RECOMP_[A-Z_]+|CMAKE_BUILD_TYPE|CMAKE_C_COMPILER|CMAKE_CXX_COMPILER|CMAKE_LINKER|CMAKE_RC_COMPILER|CMAKE_MT|CMAKE_C_FLAGS|CMAKE_CXX_FLAGS|CMAKE_EXE_LINKER_FLAGS):([A-Z]+)=(.+)$') { $a += "-D$($matches[1]):$($matches[2])=$($matches[3])" }
}
$a | ForEach-Object { "  $_" }
& "$port\tools\devenv.cmd" cmake -G Ninja -S "$port\nhl\port" -B "$port\nhl\build_pgo" -DNHL_PGO_GEN=ON @a 2>&1 | Select-Object -Last 4
& "$port\tools\devenv.cmd" ninja -C "$port\nhl\build_pgo" 2>&1 | Select-String -CaseSensitive ' error: |FAILED:|undefined symbol|Linking CXX exec|ninja: error'
Get-ChildItem "$port\nhl\build_pgo\*.exe" | ForEach-Object { "$($_.Name) $($_.Length) $($_.LastWriteTime)" }
