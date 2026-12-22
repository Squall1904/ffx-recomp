#!/usr/bin/env bash
# trim_compiler.sh <compiler folder>: takes out of a copy of LLVM-MinGW (x86_64) what the game never uses when it compiles its code
# (ee-live, vu-live): the debugger and Python, sanitizer/OpenMP runtimes, Linux and ARM runtime libraries, headers of other processors,
# Windows SDK headers and import libraries for COM/WinRT/DirectX/HTML/speech and old Visual C++ runtimes, IDL files, busybox.
set -u
C="$1"; [ -x "$C/bin/clang++.exe" ] || { echo "no compiler in $C"; exit 1; }
before=$(du -sm "$C" | cut -f1)
rm -f "$C"/bin/liblldb.dll "$C"/bin/libpython3*.dll "$C"/bin/libclang_rt.asan_dynamic-x86_64.dll "$C"/bin/libomp.dll
rm -f "$C"/x86_64-w64-mingw32/bin/libclang_rt.asan_dynamic-x86_64.dll "$C"/x86_64-w64-mingw32/bin/libomp.dll
rm -rf "$C"/busybox "$C"/lib/libscanbuild "$C"/lib/libear
R=$(ls -d "$C"/lib/clang/*/ | head -1)
rm -rf "$R"lib/linux
find "$R"lib/windows -type f ! -name 'libclang_rt.builtins-x86_64.a' -delete
( cd "$R"include && rm -rf arm_*.h arm64*.h opencl*.h altivec.h hexagon*.h hvx*.h vecintrin.h riscv*.h sifive*.h wasm*.h \
    ppc_wrappers sanitizer cuda_wrappers openmp_wrappers llvm_libc_wrappers hlsl hlsl*.h __clang_cuda*.h __clang_hip*.h __clang_spirv*.h )
I="$C"/include
rm -rf "$I"/ddk "$I"/GL "$I"/KHR "$I"/gdiplus "$I"/wrl "$I"/mach-o
find "$I" -maxdepth 1 -type f -name '*.idl' -delete
find "$I" -maxdepth 1 -type f -regex '.*/windows\..+\.h' -delete
find "$I" -maxdepth 1 -type f -regextype posix-extended -regex '.*/(mshtml|msxml|sapi|d3d|d2d|dwrite|dxgi|xaudio|mfapi|mfidl|mfobjects|mfreadwrite|mftransform|dcomp|uiautomation|shobjidl|wincodec|dshow|strmif|amvideo|vfw|wmsdk|wmp|dxva).*\.h'  -delete
L="$C"/x86_64-w64-mingw32/lib
find "$L" -maxdepth 1 -type f -regextype posix-extended -regex '.*/lib(.*apiset.*|onecore.*|windowsapp.*|mincore.*|msvcr[0-9].*|msvcp.*|nanosrv|wsmsvc|d3d.*|dxgi.*|d2d.*|dwrite.*|xaudio.*|mf.*)\.a' -delete
echo "compiler trimmed: $before MB -> $(du -sm "$C" | cut -f1) MB"
