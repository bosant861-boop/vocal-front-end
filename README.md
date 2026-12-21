# Vocal Front End (VST3)
Input gain -> lookahead limiter -> high-pass. Put it first on the VOCAL track.
Defaults: ceiling -6 dB, release 80 ms, HPF 80 Hz 12 dB/oct. About 1 ms latency (reported to the host).

## Easiest: build on GitHub (no compiler needed)
1. Make a free GitHub repo and upload this folder (keep the .github folder).
2. Open the Actions tab, wait for "Build Windows VST3" to finish (about 3 min).
3. Download the artifact "VocalFrontEnd-vst3". Copy VocalFrontEnd.vst3
   into C:\Program Files\Common Files\VST3\
4. In Reaper: Options > Preferences > Plug-ins > VST > Re-scan.

## Or build locally (Visual Studio 2022 + CMake)
git clone --depth 1 https://github.com/steinbergmedia/vst3sdk.git sdk
cd sdk && git submodule update --init --depth 1 base cmake pluginterfaces public.sdk && cd ..
cmake -S . -B build -DVST3_SDK_ROOT=sdk
cmake --build build --config Release
Result: build\VST3\Release\VocalFrontEnd.vst3
