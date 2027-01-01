# AMD FSR 3.1 upscaler

The shaders of the upscaler in AMD's FidelityFX SDK 1.1.4 (<https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK>, tag `v1.1.4`), byte for byte but for the line ends. Licence: MIT, [LICENSE.txt](LICENSE.txt).

`passes/` is the SDK's `sdk/src/backends/dx12/shaders/fsr3upscaler`, the rest its `sdk/include/FidelityFX/gpu`. Only what the seven passes include is here. Left out are its frame generation, its own sharpening and debug passes, and the shaders for GLSL.

`cmake/ScfaFsr3.cmake` puts the files into the program, and `src/scfa/gal/upscale/Fsr3Upscaler.cpp` runs them, in place of the SDK's own C++. To take a later release, copy the same files again and compare `ffx_fsr3upscaler.cpp` of both releases with what `Fsr3Upscaler.cpp` does.
