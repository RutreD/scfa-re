// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

namespace moho::movementdust
{
  /**
   * Both the merged run and the skipped indices are in original beat order.
   * Walk just this run, even when more than one resource path resolved to its bucket.
   */
  inline void KeepPackedParticles(
    std::span<const std::uint32_t> order,
    std::span<const std::uint32_t> skip,
    auto&& keep
  )
  {
    auto next = skip.begin();
    for (std::size_t i = 0; i < order.size(); ++i) {
      if (next != skip.end() && order[i] == *next)
        ++next;
      else
        keep(i);
    }
  }

  /**
   * A frame may need all ordinary buffers for guns and impacts. Beyond
   * the reserve taper the intake, nearest units first, before running dry.
   * Each material / icon-distance bin can leave one partially filled tail.
   */
  constexpr std::size_t kLanes = 32;
  constexpr std::size_t kSlots = 200;
  constexpr int Budget(
    std::size_t freeBuffers,
    std::size_t capacity,
    std::size_t held
  )
  {
    const auto reserve = capacity / 16;
    const auto cap = std::min<std::size_t>(2048, capacity / 4);
    if (freeBuffers <= reserve + kLanes || held + kLanes >= cap)
      return 0;
    const auto room = std::min(freeBuffers - reserve - kLanes, cap - held - kLanes);
    // Packed feet can all lift on the same beat. With the full dust allowance and half the world pool free,
    // let a beat use a third of the remaining dust room. Keep the same reserve and world limit.
    const std::size_t beats = cap == 2048 && freeBuffers >= capacity / 2 ? 3 : 6;
    return static_cast<int>(
      std::min({64 * kSlots, room * kSlots / beats, (freeBuffers - reserve - kLanes) * kSlots / 32})
    );
  }

  constexpr bool StartOver(
    int elapsed,
    float travelledSquared,
    float cruise
  )
  {
    if (elapsed < 1 || elapsed > 10)
      return true;
    const float reach = .16f + .18f * cruise * elapsed;
    return travelledSquared > reach * reach;
  }

  /**
   * On a slow frame keep the fraction owed to low-rate contacts but
   * neither draw a line across the missed poses nor pay back the gap.
   */
  constexpr int ContactTicks(
    int elapsed
  )
  {
    return elapsed > 3 ? 1 : elapsed;
  }

  constexpr bool ContinuesTravel(
    float x,
    float z,
    float lastX,
    float lastZ
  )
  {
    return x * x + z * z > .000001f && lastX * lastX + lastZ * lastZ > .000001f && x * lastX + z * lastZ > 0.f;
  }

  /**
   * A named footfall is already at the ground. On a plain articulated
   * leg take its last link, without adding the knee, hip or toes as feet.
   */
  constexpr int ContactRank(
    std::string_view name
  )
  {
    const auto has = [&](std::string_view s) {
      return name.find(s) != name.npos;
    };
    if (has("toe") || has("turret") || has("weapon"))
      return 0;
    if (has("footfall") || has("footcontact"))
      return 6;
    if (has("foot") && !has("footprint"))
      return 5;
    if (has("ankle"))
      return 4;
    if (has("leg_") || has("leg0") || has("walk0") || has("shin"))
      return 3;
    return has("kickup") ? 2 : has("exhaust") ? 1 : 0;
  }

  /**
   * Visit each link at most once per descendant when caching a new rig.
   * A bad parent index or a loop must not take the renderer with it.
   */
  inline void DropUpperLinks(
    std::span<int> ranks,
    auto&& parentOf
  )
  {
    for (std::size_t i = 1; i < ranks.size(); ++i) {
      if (ranks[i] < 3)
        continue;
      auto p = parentOf(i);
      for (std::size_t n = 0; n < ranks.size() && p > 0 && static_cast<std::size_t>(p) < ranks.size(); ++n) {
        if (ranks[p] > ranks[i])
          break;
        if (ranks[p] >= 3)
          ranks[p] = 0;
        p = parentOf(static_cast<std::size_t>(p));
      }
    }
  }

  constexpr bool FinishingStep(
    float motion
  )
  {
    return motion >= .012f;
  }

  constexpr int StrideTicks(
    int remaining,
    int elapsed,
    bool walking,
    float stepSquared
  )
  {
    if (!walking)
      return 0;
    return stepSquared > .000001f ? 9 : std::max(0, remaining - elapsed);
  }

  /**
   * Whether a unit travels: by its own state, or for another army's, which may not show one, by the steps drawn. A
   * walker's hull holds still in part of each stride, so a stride that has begun counts too.
   */
  constexpr bool Travels(
    bool stateSaysSo,
    bool otherArmy,
    bool observed,
    int stride
  )
  {
    return stateSaysSo || (otherArmy && (observed || stride > 0));
  }

  constexpr bool AtIcons(
    float zoom,
    float meshFade,
    float maximumFade
  )
  {
    return zoom >= std::min(meshFade, maximumFade);
  }

  enum Kind
  {
    Cloud,
    Core,
    Fine,
    Front
  };
  struct Outlet
  {
    const char* bone;
    float radius;
    float x = 0, y = 0, z = 0;
    Kind kind = Cloud;
  };
  struct Timing
  {
    float ticks = 0, mix = 0, frequency = 0, floor = 0, limit = 0, stride = 0, overlap = 0;
  };
  struct Layout
  {
    std::string_view mesh;
    float scale, speed, width, length, height;
    unsigned first, count;
    Timing timing;
    bool walking = false;
  };

#include "moho/particles/MovementDustLayouts.inl"

  struct Soil
  {
    int code, row;
    float duration, spread, frequency, material, rise;
    float begin, beginSpread, end, endSpread, velocity, velocitySpread, resistance, spin;
    bool soft;
  };

#include "moho/particles/MovementDustColours.inl"

  constexpr int kMaxContacts = 12;
  inline const Layout* Tune(
    std::string_view name
  )
  {
    name.remove_prefix(name.find_last_of('/') + 1U);
    std::string normalized(name);
    for (char& ch : normalized)
      if (ch >= 'A' && ch <= 'Z')
        ch = static_cast<char>(ch - 'A' + 'a');
    name = normalized;
    if (name.ends_with(".bp"))
      name.remove_suffix(3);
    if (name.ends_with("_mesh"))
      name.remove_suffix(5);
    const auto* hit =
      std::lower_bound(std::begin(kLayouts), std::end(kLayouts), name, [](const Layout& a, std::string_view b) {
      return a.mesh < b;
    });
    return hit != std::end(kLayouts) && hit->mesh == name ? hit : nullptr;
  }

  // Width of the immersed section at the waist and shoulders, relative
  // to the full beam. Models without measured sections use the defaults.
  struct Section
  {
    std::string_view mesh;
    float middle = .8f, upper = .48f;
  };

  inline constexpr Section kSections[] = {
    {"bal0110", .9226f, .6673f},
    {"bal0401", .9454f, .9475f},
    {"bel0307", .6728f, .22f},
    {"bel0402", 1, .7007f},
    {"brl0110", .656f, 1},
    {"brl0205", .5367f, .22f},
    {"brl0401", 1, .7593f},
    {"brmt1beetle", .8266f, .3973f},
    {"brmt2beetle", .825f, .4071f},
    {"brmt2medm", .8762f, .3049f},
    {"brmt3advbtbot", .8355f, .6241f},
    {"brmt3ava", .9007f, .7064f},
    {"brmt3cloaker", .819f, .492f},
    {"brmt3exbm", .8799f, .3334f},
    {"brmt3snake", 1, .7693f},
    {"brnt1advbot", .7114f, 1},
    {"brnt1exmob", .9077f, .4121f},
    {"brnt1extk", .9172f, .3225f},
    {"brnt3bat", .8535f, .3879f},
    {"brnt3doomsday", .9401f, 1},
    {"brnt3shbm", .9424f, .9429f},
    {"brnt3shbm2", .9256f, .9537f},
    {"brot1exm1", .7585f, .4851f},
    {"brot1extank", .9543f, .6647f},
    {"brot2exbm", 1, .6923f},
    {"brot2exm2", .604f, .6257f},
    {"brot3bt", .5533f, .6347f},
    {"brot3bt2", .7365f, .5582f},
    {"brot3btbot", .5474f, 1},
    {"brot3exm1", .7618f, .4886f},
    {"brot3hades", 1, .5905f},
    {"brot3ncm2", .9661f, .9889f},
    {"brpt1btbot", 1, .6631f},
    {"brpt1exm1", .7086f, .4916f},
    {"brpt1expbot", .7163f, 1},
    {"brpt1extank2", .9476f, .594f},
    {"brpt2btbot", .9595f, .9355f},
    {"brpt2exbot", 1, .4447f},
    {"brpt2hvbot", 1, .6475f},
    {"brpt3ml", .914f, .9454f},
    {"brpt3shbm", .9315f, .2429f},
    {"bsl0106", .8265f, .22f},
    {"bsl0310", .9305f, .9547f},
    {"dalk003", .954f, .6086f},
    {"del0204", .8528f, .9142f},
    {"drl0204", .9946f, .22f},
    {"drlk001", .4172f, .2557f},
    {"eal0001", .9697f, .9609f},
    {"eal0301", .9331f, .311f},
    {"eel0001", 1, .6304f},
    {"eel0401", .857f, .4071f},
    {"erl0001", .9968f, .9415f},
    {"erl0301", .6319f, 1},
    {"esl0001", .8471f, .5868f},
    {"gmal0401", 1, .828f},
    {"gmrl305", 1, .8509f},
    {"gmsl308", .5094f, .9872f},
    {"gmsl312", .926f, .2958f},
    {"oel0402", .9544f, .22f},
    {"orl0111", .9412f, .22f},
    {"rvcx002", .8962f, .539f},
    {"rvcx003", .2532f, .22f},
    {"rvcx004", .9821f, .6932f},
    {"rvcx005", .8235f, .7127f},
    {"rvcx007", .7076f, .22f},
    {"sal0311", .9154f, .4947f},
    {"sal0322", .4531f, .3094f},
    {"sel0322", .6115f, .6441f},
    {"srl0310", .9626f, .5283f},
    {"srl0312", .6481f, .22f},
    {"srl0403", .22f, .22f},
    {"ssl0311", .9592f, .9636f},
    {"ssl0404", .9542f, .4167f},
    {"ual0001", .9877f, .9275f},
    {"ual00011", .9797f, .9468f},
    {"ual0106", .9445f, .9122f},
    {"ual0301", .9626f, .993f},
    {"ual0303", .8334f, .9735f},
    {"ual0401", 1, .8487f},
    {"ual0402", 1, .8039f},
    {"ualew0003", .7154f, .4341f},
    {"ucl4001", .6112f, .304f},
    {"ucl4002", .5555f, .2947f},
    {"ucl4004", .8793f, .8106f},
    {"uel0001", 1, .7674f},
    {"uel00011", 1, .8649f},
    {"uel0105", .2756f, .22f},
    {"uel0106", .9972f, .7805f},
    {"uel0208", .3021f, .3884f},
    {"uel0301", .9782f, .8924f},
    {"uel0303", .9624f, .7057f},
    {"uel0309", .5279f, .5471f},
    {"uel0401", .9575f, .4845f},
    {"uelb0401", .9326f, .4537f},
    {"uelew0001", .8432f, .4131f},
    {"uelew0003", .8381f, .3682f},
    {"ugl4001", .715f, .5621f},
    {"uil2102rv", .7579f, .2866f},
    {"uil2103rv", .7623f, .353f},
    {"uix0103sc2", .8393f, .8309f},
    {"uix0117rv", .8536f, .2356f},
    {"url0001", .987f, .9434f},
    {"url00011", .9375f, .7954f},
    {"url0101", .7111f, .2347f},
    {"url0105", .2944f, .65f},
    {"url0106", .9875f, .22f},
    {"url0107", .2914f, .261f},
    {"url0203", .9177f, .9217f},
    {"url0206", .8978f, .2375f},
    {"url0208", .3024f, .2485f},
    {"url0301", .9193f, 1},
    {"url0303", .9923f, .7674f},
    {"url0309", .3369f, .3914f},
    {"url0311", .9279f, .929f},
    {"url0320", .9136f, .22f},
    {"url0401", .965f, .22f},
    {"url0402", .4257f, .22f},
    {"url4032", .7817f, .3975f},
    {"urlew0001", .7481f, .3437f},
    {"uux0101rv", 1, .3837f},
    {"uux0120rv", .6979f, .5441f},
    {"wal0401", 1, .789f},
    {"wel0309", .7988f, .9832f},
    {"wel0401", 1, .5705f},
    {"wel1409", .8537f, .3213f},
    {"wsl0202", .9637f, .2935f},
    {"wsl0205", .8026f, .6321f},
    {"wsl0302", .7464f, .9916f},
    {"wsl0308", .6692f, .563f},
    {"wsl0404", .6485f, .2505f},
    {"wza7401", .8997f, .7425f},
    {"xal0305", .9824f, .4535f},
    {"xel0209", .7712f, .7286f},
    {"xel0305", .9981f, .9791f},
    {"xrl0302", .6984f, .4722f},
    {"xrl0305", 1, .9016f},
    {"xrl0403", .8646f, .5135f},
    {"xsl0001", .9825f, .7673f},
    {"xsl00011", .8409f, .6801f},
    {"xsl0101", .9966f, .903f},
    {"xsl0104", .942f, .492f},
    {"xsl0202", .9707f, .8772f},
    {"xsl0207", .9995f, .8989f},
    {"xsl0301", .9053f, .9868f},
    {"xsl0303", .8092f, .7019f},
    {"xsl0304", .9346f, .4669f},
    {"xsl0401", .8811f, 1},
    {"xsle0001", 1, .7897f},
    {"xslew0001", 1, .6598f},
    {"xxll8383", .9761f, .832f},
    {"zxl0401", .8043f, .839f},
  };

  inline Section WaterSection(
    std::string_view mesh
  )
  {
    const auto* hit =
      std::lower_bound(std::begin(kSections), std::end(kSections), mesh, [](const Section& a, std::string_view b) {
      return a.mesh < b;
    });
    return hit != std::end(kSections) && hit->mesh == mesh ? *hit : Section{mesh};
  }

  constexpr unsigned WakeArm(
    std::string_view name
  )
  {
    return name == "LeftFrontWake" ? 1u : name == "RightFrontWake" ? 2u : name == "BackWake" ? 4u : 0u;
  }

  constexpr bool Wet(
    float water,
    float ground
  )
  {
    return water > ground + .02f;
  }

  enum class WaterContact
  {
    None,
    Feet,
    Hull,
    Hover
  };

  // On a bank the feet may be on different sides of the waterline.
  // A floating amphibian already uses the game's surface effects.
  constexpr WaterContact WaterMode(
    bool walking,
    bool hover,
    bool floating,
    bool dry,
    bool wet,
    float depth
  )
  {
    if (!wet || depth >= 1.f)
      return WaterContact::None;
    if (hover)
      return WaterContact::Hover;
    if (walking && (dry || depth < .46f) && (!floating || dry))
      return WaterContact::Feet;
    return floating ? WaterContact::None : WaterContact::Hull;
  }

  constexpr float FoamCount(
    float speed,
    float spacing,
    float detail,
    int setting
  )
  {
    const float density = std::clamp(.01f * setting, .5f, 2.f);
    return std::min(2.4f, density * std::min(1.65f, speed / spacing) * (1.f - .26f * std::clamp(detail, 0.f, 1.f)));
  }

  struct Parameters
  {
    float rate, life, spread;
  };

  inline Parameters Adjust(
    const Soil& soil,
    const Timing& t,
    Kind kind
  )
  {
    const float rate = soil.frequency * (kind == Fine ? .75f : 1.f);
    if (t.ticks <= 0.f)
      return {rate, soil.duration, soil.duration * soil.spread};
    const float target = std::min(t.ticks * soil.material, soil.duration * 1.48f);
    float life = soil.duration + (target - soil.duration) * t.mix;
    const float wanted = std::clamp(
      rate * t.frequency,
      std::min(t.floor, rate * 3.8f),
      std::max(std::min(t.floor, rate * 3.8f), std::max(rate, t.limit))
    );
    float adjusted =
      std::min(rate + (std::min(wanted, std::max(rate, t.limit)) - rate) * t.mix, rate * soil.duration / life);
    if (t.stride > 0) {
      life *= t.stride;
      adjusted /= t.stride;
    } else if (t.overlap > 0) {
      adjusted *= t.overlap;
    }
    return {adjusted, life, life * (soil.spread + (std::min(.44f, soil.spread) - soil.spread) * t.mix)};
  }

  inline const Soil& ForTerrain(
    int code
  )
  {
    switch (code) {
    case 6:
    case 154:
      code = 5;
      break;
    case 158:
    case 159:
      code = 81;
      break;
    default:
      break;
    }
    static const auto lookup = [] {
      std::array<const Soil*, 407> soils{};
      soils.fill(kSoil);
      for (const auto& soil : kSoil)
        if (soil.code >= 0 && soil.code < 407)
          soils[soil.code] = &soil;
      return soils;
    }();
    return code >= 0 && code < static_cast<int>(lookup.size()) ? *lookup[code] : kSoil[0];
  }
} // namespace moho::movementdust
