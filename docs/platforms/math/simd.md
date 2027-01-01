# SIMD

> Four numbers at once give the bits of one after another.

## Standard

- **Use:** [`moho::math::simd`](../../../src/moho/math/Simd.h).
- **Never:** intrinsics of one processor, a fused product and sum, an estimate, or a sum across the lanes.
- **Why:** each of these rounds in another way than the plain expression, or exists on one processor only.
- **Check:** [`platforms.py check`](../../../tools/docs/platforms.py) refuses a new intrinsic outside of a mark.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Four lanes

Four numbers at once give the bits of one after another.

| | |
|---|---|
| **Place** | [`Simd.h`](../../../src/moho/math/Simd.h) |
| **Differs** | SSE2 on x86 and x86-64, NEON on ARM64, plain floats elsewhere. |
| **Right** | the scalar expression's bits, NaN included. |
| **Use** | moho::math::simd |
| **Never** | a fused product and sum, an estimate of a reciprocal or root, or a sum across the lanes. |
| **Test** | [`MathTypes.SimdMatchesScalar`](../../../tests/math_types/MathTypesTests.cpp), [`NanSign.TheSizesOfFourLanesAreThoseOfOne`](../../../tests/platform/NanSignTests.cpp). GitHub runs `MathTypes.SimdMatchesScalar` on Linux x64, Windows x64, macOS ARM64; `NanSign.TheSizesOfFourLanesAreThoseOfOne` on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64 |

### Intrinsics beside the owner

Intrinsics of one processor stand beside moho::math::simd.

| | |
|---|---|
| **Place** | [`STIMap.cpp`](../../../src/moho/sim/STIMap.cpp), [`AnimKernel.h`](../../../src/moho/animation/AnimKernel.h), [`VMatrix4.h`](../../../src/moho/math/VMatrix4.h), [`Vector4f.h`](../../../src/moho/math/Vector4f.h) |
| **Differs** | SSE2 on x86-64, the scalar loop elsewhere. |
| **Right** | the scalar loop's bits. |
| **Use** | moho::math::simd |
| **Never** | \_mm\_ functions in one more place. |
| **Test** | [`MathTypes.TheTerrainsErrorHasOneResult`](../../../tests/math_types/MathTypesTests.cpp), [`MathTypes.AMatrixProductIsItsSumsInOrder`](../../../tests/math_types/MathTypesTests.cpp), [`MathTypes.FourBonesMoveAsEachAlone`](../../../tests/math_types/MathTypesTests.cpp). GitHub runs each on Linux x64, Windows x64, macOS ARM64 |

## Gaps

None known.
