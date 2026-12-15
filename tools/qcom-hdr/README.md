# Sunshine for Qualcomm X1-85 on Windows ARM64

This experimental fork adds HEVC Main 10 and AV1 Main 10 through a driver-specific D3D11 Video backend. Select **Media Foundation** or let Sunshine choose it automatically. The 8-bit encoders continue to use Media Foundation. The X1-85 converter unbinds its views while the transform remains alive. Each input sample owns an independent texture. The tray, web UI, protocol and service launcher come from the same Sunshine base.

## Scope

- Validated on Adreno X1-85, display driver 31.0.178.0, Windows 11 ARM64. The implementation checks the adapter, loaded module versions, video API revision and surface layout. No driver, firmware or registry changes are required.
- HEVC uses a P010 decoder surface. AV1 uses a shared P010 allocation with a driver-specific WDDM layout. A new driver requires validation. The Windows AV1 MFT profile enum and the private profile selector have different values.
- The direct backend accepts even dimensions from 128×128 through 3840×2160 and rates up to 240 fps. These checks bound accepted requests. Actual throughput depends on resolution and hardware.
- An encoder failure ends the affected stream. If the driver fails to acknowledge teardown, outstanding resources stay pinned and the private backend refuses new sessions until Sunshine is restarted.
- Windows HDR and a client with 10-bit decoding are required for HDR playback. This build has passed synthetic tests. Long-running sessions, display removal and a physical Moonlight client still need testing.

## Build

Use a Windows ARM64 MSYS2 CLANGARM64 environment with the dependencies in the upstream Windows workflow, static Qt 6, libtiff, HarfBuzz, PowerShell 7.3 or newer, Git and the Windows SDK. Initialize Sunshine's pinned submodules, including the FFmpeg source tree under build-deps. For a shallow clone use `--depth 1`. The prepared package is [Windows-ARM64-ffmpeg.tar.gz](https://github.com/LizardByte/build-deps/releases/download/v2026.910.121303/Windows-ARM64-ffmpeg.tar.gz). The preparation script verifies its SHA-256 and the FFmpeg revision, extracts a pristine mfenc.c, applies the included patch, and replaces that object in a build-local static archive. Other objects and the submodule checkout are left alone.

Run in PowerShell from the repository root with the CLANGARM64 tools on PATH. Use a dedicated build directory for each step.

```powershell
./tools/qcom-hdr/prepare.ps1 -Archive ../Windows-ARM64-ffmpeg.tar.gz -BuildDir ../cmake-build-qcom-mf
$ffmpeg = (Resolve-Path ../cmake-build-qcom-mf/ffmpeg).Path
cmake -G Ninja -S . -B ../cmake-build-arm64 -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=OFF -DBUILD_DOCS=OFF -DSUNSHINE_ENABLE_TRAY=ON -DSUNSHINE_USE_STATIC_QT=ON "-DFFMPEG_PREPARED_BINARIES=$ffmpeg" -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build ../cmake-build-arm64 --target sunshine -j 5
```

The release uses the supporting files from [Sunshine v2026.914.233613 ARM64 Lite](https://github.com/SunshineStream/Sunshine/releases/download/v2026.914.233613/Sunshine-Windows-ARM64-lite.zip), matching base commit `63d35f702ee9e362e43263742981836ec0710384`. Put the built executable next to those DLLs and assets. The binary is unsigned. For a matching installation, stop SunshineService, back up the executable and configuration, replace only sunshine.exe, and restart the service. To revert, stop the service, restore the old executable and start the service again.

## Validation

The preparation step exercises late output with a simulated 60 ms delay, failed and missing events, rejected drain, callback revocation and resolution boundaries without loading the video driver.

On a supported host with Windows HDR enabled, use the following commands on a complete release directory. The probe uses separate temporary settings and synthetic frames. It exits before network listeners start. The Python decoder checks use uv.

```powershell
./tools/qcom-hdr/probe.ps1 -SunshineDir ../Sunshine
./tools/qcom-hdr/probe.ps1 -SunshineDir ../Sunshine -Native
```

The HDR tests request 1920×1080 at 60 fps or 2944×1840 at 60000/1001 fps. Each codec must deliver 120 decodable 10-bit 4:2:0 frames with BT.2020/PQ signaling, full-range reference bars and independently decodable keyframes, including a forced refresh on frame 5. The separate 8-bit AV1 test checks PTS, forced refresh and queue depth. These are codec probes. They do not simulate full client transport or measure glass-to-glass latency.
