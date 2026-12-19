# Runs the speech core tests (tts/tests) on the PC with WSL or on the connected headset.
# Headset test files go to /data/local/tmp/ssc-speech.
#
#   ./tests/RunSpeechTests.ps1 -Wsl -Sanitize address,undefined
#   ./tests/RunSpeechTests.ps1 -Wsl -Sanitize thread
#   ./tests/RunSpeechTests.ps1 -Wsl -Filter service_
param(
    [string]$Sanitize = '',
    [string]$Filter = '',
    [switch]$Wsl,
    [string]$OutputDirectory = ''
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$suffix = if ($Sanitize) { '-' + ($Sanitize -replace ',', '_') } else { '' }
$mode = if ($Wsl) { 'wsl' } else { 'quest' }
$build = if ($OutputDirectory) {
    [System.IO.Path]::GetFullPath($OutputDirectory)
} else {
    Join-Path ([System.IO.Path]::GetTempPath()) "ssc-speech-$mode$suffix"
}
$type = if ($Sanitize) { 'RelWithDebInfo' } else { 'Release' }
$source = Join-Path $root 'tts/tests'

if ($Wsl) {
    $wslSource = & wsl.exe -d Ubuntu --exec wslpath -a $source
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $wslBuild = & wsl.exe -d Ubuntu --exec wslpath -a $build
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    New-Item -ItemType Directory -Path $build -Force | Out-Null
    $units = @(
        Get-ChildItem -LiteralPath $source -Filter '*.cpp' -File | ForEach-Object { "$wslSource/$($_.Name)" }
        Get-ChildItem -LiteralPath (Join-Path $root 'tts/core/src') -Filter '*.cpp' -File | ForEach-Object { "$wslSource/../core/src/$($_.Name)" }
    )
    $flags = @('-std=c++20', '-stdlib=libc++', '-funsigned-char', '-pthread', '-Wall', '-Wextra', '-O1', '-g')
    if ($Sanitize) {
        $flags += "-fsanitize=$Sanitize", '-fno-sanitize-recover=all', '-fno-omit-frame-pointer'
    }
    & wsl.exe -d Ubuntu --exec clang++ @flags @units `
        -I "$wslSource/../core/include" -I "$wslSource/../../include" `
        -isystem "$wslSource/../../bs-1.40.8/extern/includes/beatsaber-hook/shared/rapidjson/include" `
        -o "$wslBuild/core_tests"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $testArgs = @(if ($Filter) { $Filter })
    & wsl.exe -d Ubuntu --exec env UBSAN_OPTIONS=print_stacktrace=1 "$wslBuild/core_tests" @testArgs
    exit $LASTEXITCODE
}

$ndk = ([System.IO.File]::ReadAllText((Join-Path $root 'bs-1.40.8/ndkpath.txt'))).Trim() -replace '\\', '/'
$adb = (Get-Command adb -ErrorAction SilentlyContinue).Source
if (-not $adb) { $adb = Join-Path $env:LOCALAPPDATA 'Programs\SideQuest\resources\platform-tools\adb.exe' }
if (-not (Test-Path -LiteralPath $adb)) { throw 'adb not found. Install platform-tools or SideQuest.' }

& cmake -G Ninja -Wno-deprecated -S $source -B $build `
    "-DCMAKE_TOOLCHAIN_FILE=$ndk/build/cmake/android.toolchain.cmake" `
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=29 -DANDROID_STL=c++_static `
    "-DCMAKE_BUILD_TYPE=$type" "-DSPEECH_SANITIZE=$Sanitize" | Out-Null
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& cmake --build $build --target core_tests
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$remote = '/data/local/tmp/ssc-speech'
& $adb shell "mkdir -p $remote"
& $adb push (Join-Path $build 'core_tests') "$remote/core_tests" | Out-Null

$prefix = ''
if ($Sanitize) {
    # Sanitizer runtimes are shared libraries that must sit next to the test binary.
    $names = @{ 'thread' = 'tsan'; 'address' = 'asan'; 'hwaddress' = 'hwasan'; 'undefined' = 'ubsan_standalone' }
    $libDir = Get-ChildItem "$ndk/toolchains/llvm/prebuilt/windows-x86_64/lib/clang/*/lib/linux" | Select-Object -First 1
    foreach ($kind in ($Sanitize -split ',')) {
        if ($names.ContainsKey($kind)) {
            & $adb push (Join-Path $libDir "libclang_rt.$($names[$kind])-aarch64-android.so") "$remote/" | Out-Null
        }
    }
    $prefix = "LD_LIBRARY_PATH=$remote "
}

& $adb shell "chmod 755 $remote/core_tests && cd $remote && ${prefix}./core_tests $Filter"
exit $LASTEXITCODE
