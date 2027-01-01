// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Particles drawn as polygons round what shows of their texture (src/moho/particles/ParticleTrim.h) next to the same
// ones as squares, on a software Direct3D 11 device (WARP): where a square goes beyond its polygon it changes nothing
// at all, and the pictures are the same as far as a card's filter is exact, with fewer pixels shaded.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "ParticleMergeSource.h"
#include "ParticleTestGpu.h"
#include "ParticleTrimTexture.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleMerge.h"
#include "moho/particles/ParticleTrim.h"
#include "moho/render/EffectCoverPatch.h"

namespace
{
  using namespace particle_gpu;
  using namespace moho::particletrim;
  using particle_trim::Rgba8Image;

  constexpr int kRamp = 7;
  /**
   * A card weighs the texels in 256 steps. In other triangles the place of a pixel rounds to another step now and then,
   * for each particle over the pixel; WholeSquaresInOtherTrianglesDifferAsMuch has the proof.
   */
  constexpr float kRounding = 0.012F;

  /**
   * The textures of the scene, with the frames each has: soft spots, a streak, sparks, a sheet of frames.
   */
  struct Sheet
  {
    Frames frames;
    std::vector<Rgba8Image> levels;
  };

  [[nodiscard]] std::vector<Sheet> Sheets()
  {
    using particle_trim::Image;
    using particle_trim::Levels;
    using particle_trim::Set;
    std::mt19937 random(3U);
    const auto spot = [](Rgba8Image& image, const double left, const double top, const double wide, const double high) {
      for (std::uint32_t y = 0U; y < image.height; ++y) {
        for (std::uint32_t x = 0U; x < image.width; ++x) {
          const double away = std::hypot((x + 0.5 - left) / wide, (y + 0.5 - top) / high);
          if (away < 1.0) {
            const int strength = static_cast<int>(255.0 * (1.0 - away) + 1.0);
            Set(image, x, y, {strength, 200, 255 - strength, strength});
          }
        }
      }
    };
    std::vector<Sheet> sheets;
    Rgba8Image image = Image(128U, 128U);
    spot(image, 64.0, 64.0, 60.0, 60.0);
    sheets.push_back({{}, Levels(image)});
    image = Image(128U, 128U);
    spot(image, 90.0, 40.0, 12.0, 38.0);
    sheets.push_back({{}, Levels(image)});
    image = Image(64U, 64U);
    for (int spark = 0; spark < 14; ++spark) {
      Set(image, 20U + random() % 30U, 6U + random() % 30U, {255, 220, 90, 255});
    }
    sheets.push_back({{}, Levels(image)});
    image = Image(256U, 128U); // as the scene's particles want it: four frames across and two strips
    for (int frame = 0; frame < 8; ++frame) {
      spot(image, 64.0 * (frame % 4) + 26.0 + 2.0 * frame, 64.0 * (frame / 4) + 34.0, 10.0 + frame, 14.0);
    }
    sheets.push_back({{4U, 2U}, Levels(image)});
    image = Image(32U, 32U); // small on the screen's scale: always read at its largest level
    spot(image, 14.0, 18.0, 9.0, 6.0);
    sheets.push_back({{}, Levels(image)});
    return sheets;
  }

  [[nodiscard]] std::vector<Level> ForTheCard(
    const std::vector<Rgba8Image>& levels
  )
  {
    std::vector<Level> made;
    for (const Rgba8Image& level : levels) {
      made.push_back({static_cast<int>(level.width), static_cast<int>(level.height), level.rgba});
    }
    return made;
  }

  struct Added
  {
    bool soft = false; // the effect has everything the engine adds to it
    bool runs = false; // one draw with a run for each technique (ParticleMerge.h)
  };

  /**
   * The polygon a particle is drawn as.
   */
  enum class Cut
  {
    Hull,
    TooSmall,
    Whole, // the square's own outline, with a corner in the middle of each side
  };

  class Pictures
  {
  public:
    explicit Pictures(
      const std::string& original,
      const Added added,
      const UINT samples = 1U
    )
      : mSheets(Sheets())
      , mSource(original)
      , mAdded(added)
      , gpu(samples)
    {
      if (added.soft) {
        EXPECT_TRUE(moho::PatchParticleEffect(mSource).patched);
        EXPECT_TRUE(moho::effectcover::PatchParticleCover(mSource).patched);
      }
      EXPECT_TRUE(AddParticleTrim(mSource, added.runs ? moho::particlemerge::kMaxRuns : 1U, mTechniques));
      if (added.runs) {
        EXPECT_TRUE(moho::particlemerge::AddMergedParticleTechniques(mSource, mMerged));
      }
      mFunctions = Functions(mSource);
      EXPECT_TRUE(gpu.Good()) << "no WARP device";
      SetCamera(gpu);
      gpu.SetSampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_WRAP);
      gpu.constants["ScfaTrimView"] = {0.5F * kSize, 0.5F * kSize, 0.0F, 0.0F};
      gpu.constants["DragEnabled"] = {0.0F};
      for (std::size_t sheet = 0U; sheet < mSheets.size(); ++sheet) {
        gpu.SetTexture(static_cast<int>(sheet), ForTheCard(mSheets[sheet].levels));
      }
      Rgba8Image ramp = particle_trim::Image(16U, 16U);
      for (std::size_t at = 0U; at < ramp.rgba.size(); ++at) {
        ramp.rgba[at] = static_cast<std::uint8_t>(255U - at % 61U);
      }
      gpu.SetTexture(kRamp, ForTheCard({ramp}));
    }

    /**
     * Draws the technique's particles with each texture, as squares and as polygons, and compares the pictures.
     */
    void Compare(
      const std::string& name,
      const float size,
      const Cut cut = Cut::Hull
    )
    {
      const auto technique = std::find_if(mTechniques.begin(), mTechniques.end(), [&name](const Technique& one) {
        return one.name == name;
      });
      ASSERT_NE(technique, mTechniques.end()) << name;
      std::vector<Colour> pictures[2];
      std::uint64_t shaded[2]{};
      for (const Mesh mesh : {Mesh::Square, Mesh::Polygon}) {
        std::mt19937 random(23U);
        gpu.Clear();
        for (std::size_t sheet = 0U; sheet < mSheets.size(); ++sheet) {
          const Frames frames = technique->animated ? mSheets[sheet].frames : Frames{};
          const std::vector<float> particles = ParticlesOf(random, size, frames);
          Draw(name, static_cast<int>(sheet), particles, TableOf(sheet, technique->shown, frames, cut), mesh);
        }
        pictures[static_cast<int>(mesh)] = gpu.Picture();
        shaded[static_cast<int>(mesh)] = gpu.shaded;
      }
      ASSERT_FALSE(pictures[0].empty());
      ASSERT_EQ(pictures[0].size(), pictures[1].size());
      differing = 0U;
      largest = 0.0F;
      for (std::size_t pixel = 0U; pixel < pictures[0].size(); ++pixel) {
        const Colour& a = pictures[0][pixel];
        const Colour& b = pictures[1][pixel];
        const float most =
          std::max({std::fabs(a.r - b.r), std::fabs(a.g - b.g), std::fabs(a.b - b.b), std::fabs(a.a - b.a)});
        differing += most <= kRounding ? 0U : 1U;
        largest = std::max(largest, std::isfinite(most) ? most : 1.0e9F);
      }
      largestOfAll = std::max(largestOfAll, largest);
      squares += shaded[0];
      polygons += shaded[1];
    }

    /**
     * How many pixels the squares change beyond their polygons, by however little: each particle marks what its polygon
     * covers, and its square is drawn beside that.
     */
    [[nodiscard]] std::size_t ChangedOutside(
      const std::string& name,
      const float size,
      const Cut cut = Cut::Hull
    )
    {
      const auto technique = std::find_if(mTechniques.begin(), mTechniques.end(), [&name](const Technique& one) {
        return one.name == name;
      });
      if (technique == mTechniques.end() || mAdded.runs) {
        ADD_FAILURE() << name;
        return 0U;
      }
      gpu.Clear();
      const std::vector<Colour> ground = gpu.Picture();
      std::mt19937 random(23U);
      const Pass pass = PassOf(mSource, name);
      for (std::size_t sheet = 0U; sheet < mSheets.size(); ++sheet) {
        const Frames frames = technique->animated ? mSheets[sheet].frames : Frames{};
        const std::vector<float> particles = ParticlesOf(random, size, frames);
        gpu.constants["ScfaTrimHulls"] = TableOf(sheet, technique->shown, frames, cut);
        for (auto from = particles.begin(); from != particles.end(); from += kInstanceFloats) {
          const std::vector<float> one(from, from + kInstanceFloats);
          const std::vector<int> textures{static_cast<int>(sheet), kRamp};
          gpu.ClearMarks();
          const std::vector<float> soft = gpu.constants["SoftParams"];
          gpu.constants["SoftParams"][2] = 0.0F; // a texel that is too faint to be drawn is still the polygon's
          gpu.Draw(mFunctions, pass, one, textures, Mesh::Polygon, Marks::Set);
          gpu.constants["SoftParams"] = soft;
          gpu.Draw(mFunctions, pass, one, textures, Mesh::Square, Marks::Outside);
        }
      }
      const std::vector<Colour> after = gpu.Picture();
      std::size_t changed = 0U;
      for (std::size_t pixel = 0U; pixel < ground.size(); ++pixel) {
        changed += std::memcmp(&ground[pixel], &after[pixel], sizeof(Colour)) != 0 ? 1U : 0U;
      }
      return changed;
    }

    std::size_t differing = 0U; // of the last pictures
    float largest = 0.0F;
    float largestOfAll = 0.0F;  // of all pictures so far
    std::uint64_t squares = 0U; // pixels shaded so far
    std::uint64_t polygons = 0U;

  private:
    [[nodiscard]] static std::vector<float> ParticlesOf(
      std::mt19937& random,
      const float size,
      const Frames frames
    )
    {
      std::vector<float> particles = Particles(random, 10);
      for (std::size_t at = 0U; at < particles.size(); at += kInstanceFloats) {
        particles[at + 4U] *= size;
        particles[at + 16U] = 1.0F / static_cast<float>(frames.across);
        particles[at + 17U] = static_cast<float>(random() % frames.down) / static_cast<float>(frames.down);
        particles[at + 19U] = 1.0F / static_cast<float>(frames.down);
      }
      return particles;
    }

    /**
     * The shader's table for the shape of a texture.
     */
    [[nodiscard]] const std::vector<float>& TableOf(
      const std::size_t sheet,
      const Shown shown,
      const Frames frames,
      const Cut cut
    )
    {
      std::vector<float>& table = mTables[{sheet, shown, frames.across, cut}];
      if (!table.empty()) {
        return table;
      }
      Shape shape = FindShape(particle_trim::DdsOf(mSheets[sheet].levels), shown, frames);
      EXPECT_TRUE(shape.Trims()) << sheet;
      for (Hull& hull : shape.hulls) {
        for (std::size_t corner = 0U; corner < kCorners && cut != Cut::Hull; ++corner) {
          constexpr std::uint32_t kAround[kCorners][2] = {
            {0U, 0U}, {1U, 0U}, {2U, 0U}, {2U, 1U}, {2U, 2U}, {1U, 2U}, {0U, 2U}, {0U, 1U}
          };
          if (cut == Cut::Whole) {
            hull.corners[corner] = PackCorner(kAround[corner][0] * kSteps / 2U, kAround[corner][1] * kSteps / 2U);
          } else if (hull.Trims()) {
            const auto [x, y] = UnpackCorner(hull.corners[corner]);
            hull.corners[corner] = PackCorner(
              static_cast<std::uint32_t>((0.1 + 0.8 * x) * kSteps), static_cast<std::uint32_t>((0.1 + 0.8 * y) * kSteps)
            );
          }
        }
      }
      table.resize(4U * kVectors);
      WriteShape(&shape, table.data());
      return table;
    }

    void Draw(
      const std::string& name,
      const int texture,
      const std::vector<float>& particles,
      const std::vector<float>& table,
      const Mesh mesh
    )
    {
      if (!mAdded.runs) {
        gpu.constants["ScfaTrimHulls"] = table;
        gpu.Draw(mFunctions, PassOf(mSource, name), particles, {texture, kRamp}, mesh);
        return;
      }
      // The particles in two runs, of which the first has no shape.
      const moho::particlemerge::Variant* const variant = mMerged.Find(name);
      ASSERT_NE(variant, nullptr);
      std::vector<float> tables(std::size_t{4U} * kVectors);
      WriteShape(nullptr, tables.data());
      tables.insert(tables.end(), table.begin(), table.end());
      std::vector<float> runs;
      for (std::uint32_t run = 0U; run < moho::particlemerge::kMaxRuns; ++run) {
        runs.push_back(run < 2U ? 3.0F * static_cast<float>(run) : moho::particlemerge::kNoRun);
        runs.push_back(moho::particlemerge::PackRun(0U, 1U, variant->flags));
      }
      gpu.constants["ScfaMergeRuns"] = runs;
      gpu.constants["ScfaTrimHulls"] = tables;
      gpu.Draw(
        mFunctions,
        PassOf(mSource, mMerged.families[static_cast<std::size_t>(variant->family)]),
        particles,
        {texture, kRamp},
        mesh
      );
    }

    std::vector<Sheet> mSheets;
    std::string mSource;
    std::string mFunctions;
    Added mAdded;
    std::vector<Technique> mTechniques;
    moho::particlemerge::Techniques mMerged;
    std::map<std::tuple<std::size_t, Shown, std::uint16_t, Cut>, std::vector<float>> mTables;

  public:
    Gpu gpu;
  };

  void CompareAll(
    const std::string& original,
    const std::vector<std::string>& tags,
    const std::vector<float>& sizes
  )
  {
    for (const Added added : {Added{false, false}, Added{true, false}, Added{true, true}}) {
      Pictures pictures(original, added);
      for (const std::string& tag : tags) {
        for (const std::string blend :
             {"_ALPHABLEND", "_MODULATEINVERSE", "_MODULATE2XINVERSE", "_ADD", "_PREMODALPHA"}) {
          for (const float size : sizes) {
            SCOPED_TRACE(tag + blend + " size " + std::to_string(size) + (added.runs ? " merged" : ""));
            pictures.Compare(tag + blend, size);
            EXPECT_EQ(pictures.differing, 0U) << "by up to " << pictures.largest;
            if (!added.runs) {
              EXPECT_EQ(pictures.ChangedOutside(tag + blend, size), 0U);
            }
          }
        }
      }
      for (const std::string name : {"TRamp_ADD_HDR", "TRampAnimate_MODULATE2XINVERSE_HDR"}) {
        if (added.soft) {
          pictures.Compare(name, 2.5F);
          EXPECT_EQ(pictures.differing, 0U) << name << " by up to " << pictures.largest;
        }
        if (added.soft && !added.runs) {
          EXPECT_EQ(pictures.ChangedOutside(name, 2.5F), 0U) << name;
        }
      }
      std::printf(
        "%s: %.0f%% of the squares' pixels shaded, the pictures differ by %.7f at most\n",
        added.runs ? "merged" : (added.soft ? "with everything" : "the file's own"),
        100.0 * static_cast<double>(pictures.polygons) / static_cast<double>(pictures.squares),
        static_cast<double>(pictures.largestOfAll)
      );
      EXPECT_LT(pictures.polygons, pictures.squares * 9U / 10U);
    }
  }
} // namespace

TEST(
  ParticleTrimShaders,
  TheSamePictureAsTheSquares
)
{
  CompareAll(
    particle_merge::Source(),
    {"TRamp", "TRampAnimate", "TRampFlat", "TRampAlign", "TRampAnimateAlignToBone"},
    {0.3F, 1.0F, 2.5F, 6.0F}
  );
}

TEST(
  ParticleTrimShaders,
  TheSamePictureWithTheGamesShaders
)
{
  const std::string original = stock_effects::Read("particle.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  CompareAll(
    original,
    {"TRamp",
     "TRampAnimate",
     "TRampAlign",
     "TRampAnimateAlign",
     "TRampAnimateAlignToBone",
     "TRampFlat",
     "TRampAnimateFlat"},
    {1.0F, 6.0F}
  );
}

TEST(
  ParticleTrimShaders,
  TheSameWithSeveralSamplesAndAnisotropy
)
{
  Pictures pictures(particle_merge::Source(), {}, 4U);
  for (const D3D11_FILTER filter : {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_FILTER_ANISOTROPIC}) {
    pictures.gpu.SetSampler(filter, D3D11_TEXTURE_ADDRESS_WRAP);
    for (const std::string name : {"TRamp_ADD", "TRampAnimate_ALPHABLEND", "TRampFlat_PREMODALPHA", "TRampAlign_ADD"}) {
      for (const float size : {0.6F, 1.5F, 4.0F}) {
        SCOPED_TRACE(
          name + " size " + std::to_string(size) + (filter == D3D11_FILTER_ANISOTROPIC ? " anisotropic" : "")
        );
        pictures.Compare(name, size);
        EXPECT_EQ(pictures.differing, 0U) << "by up to " << pictures.largest;
        EXPECT_EQ(pictures.ChangedOutside(name, size), 0U);
      }
    }
  }
}

TEST(
  ParticleTrimShaders,
  AHullThatIsTooSmallShows
)
{
  Pictures pictures(particle_merge::Source(), {});
  pictures.Compare("TRamp_ADD", 4.0F, Cut::TooSmall);
  EXPECT_GT(pictures.differing, 100U);
  EXPECT_GT(pictures.ChangedOutside("TRamp_ADD", 4.0F, Cut::TooSmall), 100U);
}

TEST(
  ParticleTrimShaders,
  WholeSquaresInOtherTrianglesDifferAsMuch
)
{
  float largest[2]{};
  for (const Cut cut : {Cut::Hull, Cut::Whole}) {
    Pictures pictures(particle_merge::Source(), {});
    for (const std::string name : {"TRamp_PREMODALPHA", "TRampAlign_PREMODALPHA", "TRampAlign_ADD"}) {
      for (const float size : {2.5F, 6.0F}) {
        pictures.Compare(name, size, cut);
        EXPECT_EQ(pictures.differing, 0U) << name << " by up to " << pictures.largest;
      }
    }
    EXPECT_EQ(pictures.polygons < pictures.squares, cut == Cut::Hull);
    largest[static_cast<int>(cut) / 2] = pictures.largestOfAll;
  }
  std::printf("polygons differ by %.7f at most, whole squares in other triangles by %.7f\n", largest[0], largest[1]);
  EXPECT_LT(largest[0], 2.0F * largest[1]) << "that isn't rounding any more";
}
