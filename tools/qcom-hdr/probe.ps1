#requires -Version 7.3
<#
.SYNOPSIS
Validate a Sunshine folder in a new temporary directory without copying host state.
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$SunshineDir, [switch]$Native)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$path = [IO.Directory]::CreateTempSubdirectory('sunshine-hdr-').FullName
$source = (Resolve-Path $SunshineDir).Path
Write-Host "Test files in $path"
foreach ($item in 'sunshine.exe', 'assets', 'zlib1.dll', 'minhook-detours.ARM64.Release.dll') {
    Copy-Item -LiteralPath "$source/$item" -Destination $path -Recurse
}
New-Item -ItemType Directory "$path/config" | Out-Null
@('encoder = mediafoundation', 'min_log_level = 1', 'port = 48989', 'upnp = disabled') |
    Set-Content "$path/config/sunshine.conf" -Encoding ascii
$opts = [Diagnostics.ProcessStartInfo]::new("$path/sunshine.exe")
$opts.WorkingDirectory = $path
$opts.UseShellExecute = $false
$opts.CreateNoWindow = $true
$opts.WindowStyle = 'Hidden'
$opts.Environment['SUNSHINE_PROBE_ONLY'] = '1'
$opts.Environment['SUNSHINE_DUMP_PROBE'] = '1'
$opts.Environment['SUNSHINE_HDR_BARS'] = '1'
[void]$opts.Environment.Remove('SUNSHINE_AV1_QUEUE_CONTROL')
[void]$opts.Environment.Remove('SUNSHINE_QCOM_NATIVE')
$w, $h = 1920, 1080
if ($Native) {
    $opts.Environment['SUNSHINE_QCOM_NATIVE'] = '1'
    $w, $h = 2944, 1840
}
$process = [Diagnostics.Process]::Start($opts)
if (!$process.WaitForExit(150000)) {
    $process.Kill()
    throw "Probe timed out. Inspect $path/config/sunshine.log"
}
$log = Get-Content "$path/config/sunshine.log" -Raw
if ($process.ExitCode -ne 0 -or $log -match 'Qualcomm shutdown failed|Error:|Fatal:') {
    throw "Encoder probe failed. Inspect $path/config/sunshine.log"
}
foreach ($codec in 'AV1','HEVC') {
    if (!$log.Contains("ACTIVE_$($codec)_MODE: 3") -or !$log.Contains("Qualcomm $codec Main10 probe wrote 120 dummy frames")) {
        throw "$codec HDR probe failed. Inspect $path/config/sunshine.log"
    }
}
uv run --no-project --python 3.13-x86_64 --with av==19.1.0 --with numpy==2.5.5 "$PSScriptRoot/verify.py" $path $w $h
