#requires -Version 7.3
<#
.SYNOPSIS
Build the patched MF object and run host-only regression tests on Windows ARM64.
Use the same FFmpeg commit and config.h as the pinned Sunshine dependency.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][string]$BuildDir,
    [string]$Source = "$PSScriptRoot/../../third-party/build-deps/third-party/FFmpeg/FFmpeg"
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$Archive = (Resolve-Path $Archive).Path
$Source = (Resolve-Path $Source).Path
$rev = 'bf1b838f2ab88b4f8fd83443325c782ea0e0f7fa'
if ((git -C $Source rev-parse HEAD) -ne $rev) { throw "Expected FFmpeg $rev" }
if ((Get-FileHash $Archive).Hash -ne '900629D5F74F3988BF47397F8A5AA9C3926E8AEB5AEFFA31707BB16462A01780') {
    throw 'Expected Windows-ARM64-ffmpeg.tar.gz from LizardByte/build-deps v2026.910.121303'
}
$dir = (New-Item -ItemType Directory -Path $BuildDir -Force).FullName
Push-Location $dir
try {
    & "$env:SystemRoot/System32/tar.exe" -xf $Archive
    # Apply the patch to a pristine source file even if the developer has a dirty checkout.
    $work = (New-Item -ItemType Directory -Path "mf-source" -Force).FullName
    git -C $Source -c core.autocrlf=false archive --format=tar --output="$dir/mf.tar" $rev libavcodec/mfenc.c
    & "$env:SystemRoot/System32/tar.exe" -xf mf.tar -C $work
    git -C $work init -q
    git -C $work -c core.autocrlf=false apply --whitespace=error "$PSScriptRoot/ffmpeg-mf.patch"
    Copy-Item ffmpeg/include/config.h config.h -Force
    $flags = @('-std=c17','-O2','-DHAVE_AV_CONFIG_H','-D_WIN32_WINNT=0x0A00','-I.',"-I$Source", "-I$Source/libavcodec",'-Iffmpeg/include')
    clang @flags -c "$work/libavcodec/mfenc.c" -o mfenc.o
    llvm-ar r ffmpeg/lib/libavcodec.a mfenc.o
    if (@(llvm-ar t ffmpeg/lib/libavcodec.a | Where-Object { $_ -eq 'mfenc.o' }).Count -ne 1) {
        throw 'Expected one MF encoder object'
    }
    # Exercise the actual patched functions with synthetic COM events and a deterministic clock.
    $code = [IO.File]::ReadAllText("$work/libavcodec/mfenc.c")
    function Get-MfSourceRange([string]$from,[string]$to) {
        $begin = $code.IndexOf($from)
        $end = $code.IndexOf($to,$begin)
        if ($begin -lt 0 -or $end -le $begin) {throw "Missing source markers for $from"}
        $code.Substring($begin, $end-$begin)
    }
    Get-MfSourceRange '#define COBJMACROS' 'static int mf_choose_output_type' | Set-Content mf-test-headers.h
    Get-MfSourceRange 'enum MFWaitMode' 'static AVRational mf_get_tb' | Set-Content mf-test-wait.h
    Get-MfSourceRange 'static int mf_send_sample' 'static int mf_receive_sample' | Add-Content mf-test-wait.h
    Get-MfSourceRange 'static int mf_receive_packet' 'static int64_t mf_enca_output_score' | Set-Content mf-test-receive.h
    clang @flags "$PSScriptRoot/mf-wait-test.c" -lmfuuid -o mf-wait-test.exe
    & "$dir/mf-wait-test.exe"
    clang++ -std=c++23 -O2 -D_WIN32_WINNT=0x0A00 "$PSScriptRoot/session-test.cpp" -o session-test.exe
    & "$dir/session-test.exe"
    Write-Host "Set FFMPEG_PREPARED_BINARIES to $dir/ffmpeg"
} finally {
    Pop-Location
}
