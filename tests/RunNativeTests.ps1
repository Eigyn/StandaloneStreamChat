param(
    [Parameter(Mandatory=$true)][string]$OutputDirectory,
    [switch]$RunOnQuest,
    [string]$AdbPath = '',
    [string]$Serial = '',
    # Build and run on the PC (Ubuntu in WSL) under sanitizers; -Sanitize thread looks for data races.
    [switch]$Wsl,
    [string]$Sanitize = 'address,undefined'
)
$ErrorActionPreference = 'Stop'
if ($Wsl -and $RunOnQuest) { throw 'Choose -Wsl or -RunOnQuest.' }
$qmodRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$outputRoot = [System.IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path (Join-Path $outputRoot 'shim/Chat') -Force | Out-Null
$utf8 = [System.Text.UTF8Encoding]::new($false)
# Keep JSON helper bodies unchanged; replace only their Unity include chain.
$json = [System.IO.File]::ReadAllText((Join-Path $qmodRoot 'include/Chat/Json.hpp'))
$headers = '#include "rapidjson/document.h"' + [Environment]::NewLine + '#include "rapidjson/stringbuffer.h"' + [Environment]::NewLine + '#include "rapidjson/writer.h"'
# Config.cpp only needs the JSON headers and a test-owned settings directory.
New-Item -ItemType Directory -Path (Join-Path $outputRoot 'shim/scotland2/shared') -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $outputRoot 'shim/Compat.hpp'), $headers + [Environment]::NewLine + '#include "rapidjson/prettywriter.h"', $utf8)
[System.IO.File]::WriteAllText((Join-Path $outputRoot 'shim/scotland2/shared/modloader.h'), 'namespace modloader { std::filesystem::path get_external_dir(); }', $utf8)
[System.IO.File]::WriteAllText((Join-Path $outputRoot 'shim/Chat/Json.hpp'), $json.Replace('#include "Compat.hpp"', $headers), $utf8)
$logging = '#pragma once' + [Environment]::NewLine + '#include "fmt/format.h"' + [Environment]::NewLine + '#define INFO(...) ((void)0)' + [Environment]::NewLine + '#define DEBUG(...) ((void)0)' + [Environment]::NewLine + '#define ERROR(...) ((void)0)' + [Environment]::NewLine + '#define WARNING(...) ((void)0)'
[System.IO.File]::WriteAllText((Join-Path $outputRoot 'shim/logging.hpp'), $logging, $utf8)
# ChatManager.cpp only hands requests and moderation to the request queue, which needs the game.
New-Item -ItemType Directory -Path (Join-Path $outputRoot 'shim/Requests') -Force | Out-Null
$requests = '#pragma once' + [Environment]::NewLine + '#include "Chat/ChatMessage.hpp"' + [Environment]::NewLine + 'namespace StandaloneStreamChat::Requests { struct SongRequestManager { static SongRequestManager& Instance() { static SongRequestManager instance; return instance; } void OnChatMessage(Chat::ChatMessage const&) {} void OnModeration(Chat::ChatMessage const&) {} }; }'
[System.IO.File]::WriteAllText((Join-Path $outputRoot 'shim/Requests/SongRequestManager.hpp'), $requests, $utf8)
# The build passes VERSION on the command line; BeatSaver.cpp's User-Agent needs one.
$versionShim = Join-Path $outputRoot 'shim/version.hpp'
[System.IO.File]::WriteAllText($versionShim, '#define VERSION "native-test"' + [Environment]::NewLine + '#define MOD_ID "StandaloneStreamChatTest"', $utf8)
# Exercise the production download queue without requiring a Unity process.
$atlas = [System.IO.File]::ReadAllText((Join-Path $qmodRoot 'src/UI/EmoteAtlas.cpp'))
$start = $atlas.IndexOf('    // One worker,')
$end = $atlas.IndexOf('    EmoteAtlas& EmoteAtlas::Instance()')
if ($start -lt 0 -or $end -le $start) { throw 'Production downloader boundaries changed.' }
$downloader = 'namespace StandaloneStreamChat::UI { constexpr size_t MaxDownloadBytes = 2 * 1024 * 1024;' + [Environment]::NewLine + $atlas.Substring($start, $end - $start) + [Environment]::NewLine + '}'
[System.IO.File]::WriteAllText((Join-Path $outputRoot 'shim/Downloader-under-test.hpp'), $downloader, $utf8)
$ndk = ([System.IO.File]::ReadAllText((Join-Path $qmodRoot 'bs-1.40.8/ndkpath.txt'))).Trim()
$compiler = Join-Path $ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/aarch64-linux-android29-clang++.cmd'
$includeArgs = @('-std=c++23','-O1','-DFMT_HEADER_ONLY','-include',$versionShim,'-I',(Join-Path $outputRoot 'shim'),'-I',(Join-Path $qmodRoot 'include'),'-I',(Join-Path $qmodRoot 'bs-1.40.8/extern/includes'),'-I',(Join-Path $qmodRoot 'bs-1.40.8/extern/includes/beatsaber-hook/shared/rapidjson/include'),'-I',(Join-Path $qmodRoot 'bs-1.40.8/extern/includes/fmt/fmt/include'),'-I',(Join-Path $qmodRoot 'bs-1.40.8/extern/includes/paper2_scotland2/shared/utfcpp/source'))
function ConvertTo-WslPath([string]$Path) {
    if ($Path -notmatch '^([A-Za-z]):(.*)$') { return $Path }
    '/mnt/' + $Matches[1].ToLower() + $Matches[2].Replace('\', '/')
}
function Invoke-Compiler {
    if (-not $Wsl) { & $compiler @args; return }
    # libc++ and unsigned char match the Quest build.
    $pcFlags = '-stdlib=libc++', '-funsigned-char', '-g', "-fsanitize=$Sanitize", '-fno-sanitize-recover=all'
    & wsl.exe -d Ubuntu --exec clang++ @pcFlags @($args | ForEach-Object { ConvertTo-WslPath $_ })
}
$units = @((Join-Path $PSScriptRoot 'ChatNativeTests.cpp'))
foreach ($file in @('Config.cpp','Chat/TwitchIrcClient.cpp','Chat/IrcMessage.cpp','Chat/ChatService.cpp','Chat/ThirdPartyEmotes.cpp','Chat/YouTubeChatClient.cpp','Chat/KickChatClient.cpp','Chat/ChatFilter.cpp','Chat/ChatManager.cpp','Requests/BsrCommand.cpp','Requests/BeatSaver.cpp','UI/GifDecoder.cpp','UI/PanelTexture.cpp')) { $units += Join-Path $qmodRoot ('src/' + $file) }
$objects = @()
$compileLog = Join-Path $outputRoot 'compile.log'
Set-Content -LiteralPath $compileLog -Value ''
foreach ($unit in $units) {
    $object = Join-Path $outputRoot (([System.IO.Path]::GetFileNameWithoutExtension($unit)) + '.o')
    Invoke-Compiler @includeArgs -c $unit -o $object *>> $compileLog
    if ($LASTEXITCODE -ne 0) { Get-Content -LiteralPath $compileLog -Tail 30; throw 'Native test compilation failed.' }
    $objects += $object
}
$binary = Join-Path $outputRoot 'ssc-chat-native-tests'
Invoke-Compiler -static-libstdc++ -pthread @objects -o $binary *>> $compileLog
if ($LASTEXITCODE -ne 0) { Get-Content -LiteralPath $compileLog -Tail 30; throw 'Native test linking failed.' }
Write-Output 'Native tests compiled from production sources.'
if ($Wsl) {
    & wsl.exe -d Ubuntu --exec env UBSAN_OPTIONS=print_stacktrace=1 (ConvertTo-WslPath $binary) 2>&1 | Tee-Object -FilePath (Join-Path $outputRoot 'results.txt')
    if ($LASTEXITCODE -ne 0) { throw ('Native tests failed: ' + $LASTEXITCODE) }
}
if ($RunOnQuest) {
    if (-not $AdbPath) { $AdbPath = (Get-Command adb -ErrorAction Stop).Source }
    $deviceArgs = @(); if ($Serial) { $deviceArgs = @('-s', $Serial) }
    $remote = '/data/local/tmp/ssc-chat-native-tests'
    & $AdbPath @deviceArgs push $binary $remote
    if ($LASTEXITCODE -ne 0) { throw 'Could not stage native tests.' }
    try {
        & $AdbPath @deviceArgs shell chmod 700 $remote
        if ($LASTEXITCODE -ne 0) { throw 'Could not mark native tests executable.' }
        $results = & $AdbPath @deviceArgs shell $remote
        $testExit = $LASTEXITCODE
        $results | Set-Content -LiteralPath (Join-Path $outputRoot 'results.txt') -Encoding utf8
        $results
        if ($testExit -ne 0) { throw ('Native tests failed: ' + $testExit) }
    } finally { & $AdbPath @deviceArgs shell rm $remote }
}
