AMD Anti-Lag 2 SDK v2.0.0a (https://github.com/GPUOpen-LibrariesAndSDKs/AntiLag2-SDK, commit 390aa4a), MIT (LICENSE.txt).
One change in ffx_antilag2_dx12.h, marked "re4r-dlss": static_cast -> reinterpret_cast for GetProcAddress (clang rejects the
MSVC-only cast from void* to a function pointer).
