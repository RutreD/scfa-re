// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// ren_GroundSunOnce (moho/render/shadow/GroundSunMath.h): the shadow coordinates a terrain vertex shader makes of a
// ground point lead back to that point, so a pixel shader finds the pixel where the ground's sun term is stored.

#include <array>
#include <cmath>
#include <gtest/gtest.h>

#include "moho/render/shadow/GroundSunMath.h"

namespace
{
  using Matrix = std::array<float, 16>; // row-major, row vectors
  using Point = std::array<float, 4>;

  Point Through(
    const Point& p,
    const Matrix& m
  )
  {
    Point out{};
    for (int column = 0; column < 4; ++column) {
      out[column] = p[0] * m[column] + p[1] * m[4 + column] + p[2] * m[8 + column] + p[3] * m[12 + column];
    }
    return out;
  }

  /**
   * A light from the south-east and above, looking at (512, 20, 512): rotation, translation and a parallel box.
   */
  Matrix LightViewProjection()
  {
    const double sun[3] = {0.5, -0.7, 0.3};
    const double length = std::sqrt(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
    const double z[3] = {sun[0] / length, sun[1] / length, sun[2] / length};
    const double xLength = std::sqrt(z[2] * z[2] + z[0] * z[0]);
    const double x[3] = {z[2] / xLength, 0.0, -z[0] / xLength}; // up x z
    const double y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
    const double eye[3] = {512.0 - z[0] * 1500.0, 20.0 - z[1] * 1500.0, 512.0 - z[2] * 1500.0};
    const double width = 1400.0;
    const double nearZ = 10.0;
    const double farZ = 3000.0;
    const double scale[3] = {2.0 / width, 2.0 / width, 1.0 / (farZ - nearZ)};
    const double* const axes[3] = {x, y, z};
    Matrix m{};
    for (int column = 0; column < 3; ++column) {
      const double* const axis = axes[column];
      for (int row = 0; row < 3; ++row) {
        m[row * 4 + column] = static_cast<float>(axis[row] * scale[column]);
      }
      const double moved = -(axis[0] * eye[0] + axis[1] * eye[1] + axis[2] * eye[2]);
      m[12 + column] = static_cast<float>((moved - (column == 2 ? nearZ : 0.0)) * scale[column]);
    }
    m[15] = 1.0f;
    return m;
  }

  /**
   * The inverse of a matrix whose last column is (0, 0, 0, 1), in doubles.
   */
  Matrix InverseOfParallel(
    const Matrix& m
  )
  {
    const double a[3][3] = {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}};
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
      a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    double inverse[3][3];
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) {
        const int i1 = (i + 1) % 3;
        const int i2 = (i + 2) % 3;
        const int j1 = (j + 1) % 3;
        const int j2 = (j + 2) % 3;
        inverse[j][i] = (a[i1][j1] * a[i2][j2] - a[i1][j2] * a[i2][j1]) / det;
      }
    }
    Matrix out{};
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) {
        out[i * 4 + j] = static_cast<float>(inverse[i][j]);
      }
    }
    for (int j = 0; j < 3; ++j) {
      out[12 + j] = static_cast<float>(-(m[12] * inverse[0][j] + m[13] * inverse[1][j] + m[14] * inverse[2][j]));
    }
    out[15] = 1.0f;
    return out;
  }

  /**
   * What the terrain's vertex shaders do to a point's position in the light's box.
   */
  Point VertexShaderCoords(
    const Point& ground,
    const Matrix& light
  )
  {
    Point c = Through(ground, light);
    c[0] = (c[0] + c[3]) * 0.5f;
    c[1] = (-c[1] + c[3]) * 0.5f;
    c[2] -= moho::groundsun::kVertexShaderDepthEpsilon;
    return c;
  }

  TEST(
    GroundSunMath,
    ShadowCoordinatesLeadBackToTheGroundPoint
  )
  {
    const Matrix light = LightViewProjection();
    ASSERT_TRUE(moho::groundsun::ParallelLight(light.data()));
    const Matrix inverse = InverseOfParallel(light);
    Matrix back{};
    moho::groundsun::WorldFromShadowCoords(inverse.data(), back.data());
    for (const Point& ground : {
           Point{512.0f, 20.0f, 512.0f, 1.0f},
           Point{0.0f, 0.0f, 0.0f, 1.0f},
           Point{1024.0f, 64.0f, 1024.0f, 1.0f},
           Point{100.5f, 31.25f, 900.75f, 1.0f},
           Point{777.0f, 3.0f, 12.0f, 1.0f},
         }) {
      const Point found = Through(VertexShaderCoords(ground, light), back);
      // a pixel is 0.01 of a unit wide at the closest zoom at 3840 x 2160
      EXPECT_NEAR(found[0], ground[0], 2.0e-3f);
      EXPECT_NEAR(found[1], ground[1], 2.0e-3f);
      EXPECT_NEAR(found[2], ground[2], 2.0e-3f);
      EXPECT_NEAR(found[3], 1.0f, 1.0e-5f);
    }
  }

  TEST(
    GroundSunMath,
    TheDepthEpsilonIsPutBack
  )
  {
    // without it the point would lie 0.01 of the light's depth range, some 30 units, towards the light
    const Matrix light = LightViewProjection();
    const Matrix inverse = InverseOfParallel(light);
    Matrix back{};
    moho::groundsun::WorldFromShadowCoords(inverse.data(), back.data());
    const Point ground{512.0f, 20.0f, 512.0f, 1.0f};
    Point coords = VertexShaderCoords(ground, light);
    coords[2] += moho::groundsun::kVertexShaderDepthEpsilon; // as if the vertex shader had not moved it
    const Point found = Through(coords, back);
    const float apart = std::sqrt(
      (found[0] - ground[0]) * (found[0] - ground[0]) + (found[1] - ground[1]) * (found[1] - ground[1]) +
      (found[2] - ground[2]) * (found[2] - ground[2])
    );
    EXPECT_NEAR(apart, 0.01f * 2990.0f, 0.05f);
  }

  TEST(
    GroundSunMath,
    OnlyAParallelLightQualifies
  )
  {
    Matrix light = LightViewProjection();
    EXPECT_TRUE(moho::groundsun::ParallelLight(light.data()));
    light[11] = 1.0f; // a perspective's w
    light[15] = 0.0f;
    EXPECT_FALSE(moho::groundsun::ParallelLight(light.data()));
    Matrix scaled = LightViewProjection();
    scaled[15] = 2.0f;
    EXPECT_FALSE(moho::groundsun::ParallelLight(scaled.data()));
  }
} // namespace
