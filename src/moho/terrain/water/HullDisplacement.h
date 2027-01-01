// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "HullFoot.h"
#include "WaterSimParams.h"

/**
 * What a body has done to the water between two frames, as the change of the volume it takes up in every bin of the
 * world (HullFoot.h). Pure functions on plain numbers (no engine types), so the headless lab can drive it too.
 *
 * A body keeps its volume in a bin while it sits still (no change, no wave). A body that moves into a bin raises the
 * water there (positive change: the bow wave, the splash of a crash), one that leaves a bin leaves a gap the water runs
 * into (negative change: the trough and the wash behind a stern). A body that is seen for the first time makes nothing
 * happen (a unit that comes into view is not a splash).
 */
namespace moho::water
{
  constexpr float kBodyBin = 1.0f; // world units
  constexpr float kMinWakeLayer = 0.18f;

  struct BodyBin
  {
    std::int32_t ix = 0;
    std::int32_t iz = 0;
    float volume = 0.0f; // world units cubed
  };

  /**
   * A broad hull couples to deeper water than a narrow one. Use its shorter model span in world units so
   * turning the ship doesn't change the response. These are visual tuning values for the half-unit wave grid.
   */
  inline float WakeLayer(
    const HullFoot& foot,
    const float sx,
    const float sz
  )
  {
    const float beam = std::min(foot.nx * foot.cellX * sx, foot.nz * foot.cellZ * sz);
    return std::clamp(0.08f * beam, kMinWakeLayer, 0.32f);
  }

  /**
   * Broad hulls already leave a wider trail. Ease only the extra wash above the bow's foam yield so the
   * original wake particles can show through. The coefficient stays the same if a move spans several frames.
   */
  inline float WakeWashFoam(
    const HullFoot& foot,
    const float sx,
    const float sz
  )
  {
    const float weight = kMinWakeLayer / WakeLayer(foot, sx, sz);
    return kBodyBowFoam + (kBodyWashFoam - kBodyBowFoam) * weight;
  }

  inline float BodyFoam(
    const float delta,
    const float wash
  )
  {
    return delta < 0.0f ? -wash * delta : kBodyBowFoam * delta;
  }

  /**
   * The signed change of submerged volume already places the wave. Give both signs the same gain so a
   * translating hull still puts back the water it displaces. Only the foam differs across the beam.
   */
  struct BodyWake
  {
    float push = 1.f;
    float wash = kBodyWashFoam;
    float reach = 0.f;
    float sideX = 0.f;
    float sideZ = 0.f;
    float acrossX = 0.f;
    float acrossZ = 0.f;
    float halfBeam = 0.f;
    float run = 0.f;
    float forwardScale = 0.f;
    float entry = 0.f;

    /**
     * The grid point is often just under the hull. Move its pressure out towards the wet edge,
     * continuously across the keel, so even a narrow bow makes contact with the visible water.
     */
    float Offset(
      const float x,
      const float z
    ) const
    {
      const float side = std::clamp(x * acrossX + z * acrossZ, -1.f, 1.f);
      const float offset = reach * (1.5f - 0.5f * side * side);
      // The footprint is splatted across bins a unit apart. On a slender hull an outer bin
      // can already lie beyond the beam. Keep it by the shoulder as the keel crosses a bin.
      const float edge = halfBeam - std::fabs(x * sideX + z * sideZ);
      return side * std::clamp(edge, -reach, offset);
    }

    /**
     * Only water actually taken up at the forward end of the hull can form a bow lip. A ship
     * running into its own old wash does not brighten the water at its stern a second time.
     */
    float Contact(
      const float x,
      const float z,
      const float delta
    ) const
    {
      if (delta <= 0.f) {
        return 0.f;
      }
      const float ahead = (x * sideZ - z * sideX) * forwardScale;
      return delta * entry * std::clamp(ahead, 0.f, 1.f);
    }

    float Foam(
      const float x,
      const float z,
      const float delta
    ) const
    {
      const float side = std::min(1.f, std::fabs(x * acrossX + z * acrossZ));
      if (delta >= 0.f) {
        // The bow sheds water at both shoulders. The bin's change in draft sets how much breaks.
        const float bow = std::min(delta, Contact(x, z, delta));
        return kBodyBowFoam * (delta + bow * run * (0.35f + side));
      }
      // Leave room down the middle for the original stern particles.
      return BodyFoam(delta, wash * (1.f - 0.65f * run * (1.f - side * side)));
    }
  };

  inline BodyWake HullWakeResponse(
    const HullFoot& foot,
    const float sx,
    const float sz,
    const float vx,
    const float vz
  )
  {
    BodyWake wake;
    wake.wash = WakeWashFoam(foot, sx, sz);
    const float speed2 = vx * vx + vz * vz;
    if (!(speed2 > 0.f) || !std::isfinite(speed2)) {
      return wake;
    }

    // Speed relative to hull length: a fast frigate has a steeper bow wave than a long ship at the same speed.
    const float spanX = foot.nx * foot.cellX * sx;
    const float spanZ = foot.nz * foot.cellZ * sz;
    const float length = std::max(spanX, spanZ);
    const float beam = std::max(1.f, std::min(spanX, spanZ));
    wake.run = speed2 / (speed2 + length);
    const float speed = std::sqrt(speed2);
    wake.sideX = -vz / speed;
    wake.sideZ = vx / speed;
    wake.acrossX = 2.f * wake.sideX / beam;
    wake.acrossZ = 2.f * wake.sideZ / beam;
    wake.halfBeam = 0.5f * beam;
    wake.push = 1.f + 0.24f * wake.run;
    // A narrow hull shares its small displacement with the same half-unit cells as a deep one.
    wake.forwardScale = 3.f / std::max(1.f, length);
    wake.entry = 78.f * wake.run / beam;
    wake.reach = std::min(0.22f + 0.18f * beam, 0.65f * kBodyRadius) * (2.f - wake.run) * wake.run;
    return wake;
  }

  /**
   * A column one layer deep keeps its original weight. Thin edges gain influence and a deep keel approaches
   * twice the layer smoothly. The footprint and its signed change still supply the direction and the shape.
   */
  inline float WakeDraft(
    const float draft,
    const float layer
  )
  {
    return draft * (2.0f * layer) / (draft + layer);
  }

  /**
   * The volume of a body in the bins of the world: every column of its footprint (HullFoot.h) is put where the pose of
   * the body (`rotate(x, y, z, wx, wy, wz)` turns a model offset, already scaled, into a world offset) takes it.
   */
  template <class Rotate>
  void BodyBins(
    const HullFoot& foot,
    const float px,
    const float py,
    const float pz,
    const float sx,
    const float sy,
    const float sz,
    const float waterY,
    Rotate&& rotate,
    std::vector<BodyBin>& out
  )
  {
    const float area = foot.cellX * sx * foot.cellZ * sz;
    const float layer = WakeLayer(foot, sx, sz);
    for (int j = 0; j < foot.nz; ++j) {
      for (int i = 0; i < foot.nx; ++i) {
        const int k = j * kFootMax + i;
        if (!foot.has[k]) {
          continue;
        }
        const float mx = foot.x0 + (static_cast<float>(i) + 0.5f) * foot.cellX;
        const float mz = foot.z0 + (static_cast<float>(j) + 0.5f) * foot.cellZ;
        const float my = 0.5f * (foot.bottom[k] + foot.top[k]);
        float wx, wy, wz;
        rotate(mx * sx, my * sy, mz * sz, wx, wy, wz);
        const float height = (foot.top[k] - foot.bottom[k]) * sy;
        const float columnBottom = py + wy - 0.5f * height;
        const float columnTop = py + wy + 0.5f * height;
        float depth = std::min(columnTop, waterY) - columnBottom;
        if (!(depth > 0.0f)) {
          continue;
        }
        depth = WakeDraft(depth, layer);
        if (columnTop < waterY) {
          depth *= std::exp(-(waterY - columnTop) / 3.0f);
        }
        const float volume = depth * area;
        const float gx = (px + wx) / kBodyBin - 0.5f;
        const float gz = (pz + wz) / kBodyBin - 0.5f;
        const float fx = gx - std::floor(gx);
        const float fz = gz - std::floor(gz);
        const std::int32_t ix = static_cast<std::int32_t>(std::floor(gx));
        const std::int32_t iz = static_cast<std::int32_t>(std::floor(gz));
        out.push_back({ix, iz, volume * (1.0f - fx) * (1.0f - fz)});
        out.push_back({ix + 1, iz, volume * fx * (1.0f - fz)});
        out.push_back({ix, iz + 1, volume * (1.0f - fx) * fz});
        out.push_back({ix + 1, iz + 1, volume * fx * fz});
      }
    }
  }

  /**
   * Everything that decides the bins of a body: where it stands, how it is turned and scaled, the level of the water
   * at its place and the shape its columns come from (`shape` is any pointer that is the same for the same shape).
   */
  struct BodyPose
  {
    float values[11] = {};
    const void* shape = nullptr;

    friend bool operator==(
      const BodyPose& a,
      const BodyPose& b
    )
    {
      for (int i = 0; i < 11; ++i) {
        if (!(a.values[i] == b.values[i])) {
          return false;
        }
      }
      return a.shape == b.shape;
    }
  };

  /**
   * The current frame's movers only. If a change would straddle the end of the source buffer, start the next
   * water step with that body. Match by identity because the camera can change the order of the mesh batches.
   */
  struct BodyMove
  {
    const void* id;
    const HullFoot* foot;
    BodyPose pose;
    float radius;
    float height;
    float vx = 0.f;
    float vz = 0.f;
  };

  class BodyMoves
  {
  public:
    void BeginFrame()
    {
      moves_.clear();
    }

    void Add(
      const BodyMove& move
    )
    {
      moves_.push_back(move);
    }

    template <class Apply>
    void TakeStep(
      Apply&& apply
    )
    {
      std::size_t i = 0;
      if (resume_ != nullptr) {
        // The mesh batches may alternate A B C D and C B A D. With room for two bodies, simply
        // restarting at C and A serves B twice and D never. Keep a circular order while backlogged.
        const std::less<const void*> before;
        std::sort(moves_.begin(), moves_.end(), [&](const BodyMove& a, const BodyMove& b) {
          return before(a.id, b.id);
        });
        while (i < moves_.size() && before(moves_[i].id, resume_)) {
          ++i;
        }
        if (i == moves_.size()) {
          i = 0;
        }
        resume_ = nullptr;
      }
      for (std::size_t n = 0; n < moves_.size(); ++n) {
        if (!apply(moves_[i])) {
          resume_ = moves_[i].id;
          // A large hull can find too little space even when it goes first (e.g. during a barrage).
          // Give smaller ones a turn too, so it cannot block the whole fleet indefinitely.
          if (n != 0U) {
            break;
          }
        }
        if (++i == moves_.size()) {
          i = 0;
        }
      }
    }

  private:
    std::vector<BodyMove> moves_;
    const void* resume_ = nullptr;
  };

  /**
   * A moving hull can put hundreds of column contributions into only a few dozen neighbouring bins.
   * Sum those in a small grid and read it in the same (z, x) order as the merge below. Keep sorting sparse
   * footprints. Positions are signed and an unusually large model can span more than an int's range.
   */
  inline bool MergeBodyGrid(
    const std::vector<BodyBin>& bins,
    std::vector<BodyBin>& merged
  )
  {
    if (bins.size() < 32U) {
      return false;
    }
    auto x0 = bins.front().ix, x1 = x0;
    auto z0 = bins.front().iz, z1 = z0;
    for (const BodyBin& b : bins) {
      x0 = std::min(x0, b.ix);
      x1 = std::max(x1, b.ix);
      z0 = std::min(z0, b.iz);
      z1 = std::max(z1, b.iz);
    }
    constexpr int capacity = 256;
    const std::int64_t width = static_cast<std::int64_t>(x1) - x0 + 1;
    const std::int64_t height = static_cast<std::int64_t>(z1) - z0 + 1;
    if (
      width > capacity || height > capacity || width * height > capacity ||
      static_cast<std::size_t>(width * height) > bins.size()
    ) {
      return false;
    }
    float volume[capacity] = {};
    for (const BodyBin& b : bins) {
      volume[(b.iz - z0) * width + (b.ix - x0)] += b.volume;
    }
    merged.reserve(static_cast<std::size_t>(width * height));
    for (int z = 0; z < height; ++z) {
      for (int x = 0; x < width; ++x) {
        const float v = volume[z * width + x];
        if (v != 0.0f) {
          merged.push_back({x0 + x, z0 + z, v});
        }
      }
    }
    return true;
  }

  class BodyTracker
  {
  public:
    void BeginFrame()
    {
      ++frame_;
    }

    /**
     * True when `id` was updated before and `pose` is exactly the pose of that update: its bins are what they were, so
     * every delta an Update would find is zero and nothing is emitted.
     */
    bool Hold(
      const void* const id,
      const BodyPose& pose
    )
    {
      const auto found = bodies_.find(id);
      if (
        found == bodies_.end() || found->second.frame == 0U || !found->second.known || !(found->second.pose == pose)
      ) {
        return false;
      }
      found->second.frame = frame_;
      return true;
    }

    /**
     * True when `id` was not seen last frame, or with another shape (it came into view, or changed its level of
     * detail): nothing to emit, so only its pose is remembered and its bins are worked out when it moves (EarlierPose).
     */
    bool SeeFirst(
      const void* const id,
      const BodyPose& pose
    )
    {
      Entry& entry = bodies_[id];
      if (entry.frame != 0U && entry.known && entry.pose.shape == pose.shape) {
        entry.frame = frame_; // still in view even when its displacement waits for a water step
        return false;
      }
      entry.bins.clear();
      entry.worked = false;
      entry.frame = frame_;
      entry.pose = pose;
      entry.known = true;
      return true;
    }

    /**
     * The pose SeeFirst remembered while the bins of it were not worked out yet, else null.
     */
    const BodyPose* EarlierPose(
      const void* const id
    ) const
    {
      const auto found = bodies_.find(id);
      return found != bodies_.end() && found->second.known && !found->second.worked ? &found->second.pose : nullptr;
    }

    /**
     * The pose the bins of the last Update of `id` were worked out from.
     */
    void Remember(
      const void* const id,
      const BodyPose& pose
    )
    {
      const auto found = bodies_.find(id);
      if (found != bodies_.end()) {
        found->second.pose = pose;
        found->second.known = true;
      }
    }

    /**
     * `now` is the volume of the body in the bins it touches now (any order, bins may repeat). False defers
     * the entire change without emitting anything or advancing the remembered volume.
     */
    template <class Emit>
    bool Update(
      const void* const id,
      std::vector<BodyBin>& now,
      Emit&& emit,
      const bool first = false,
      const bool useGrid = false,
      const std::size_t room = SIZE_MAX
    )
    {
      std::vector<BodyBin> merged;
      if (!useGrid || !MergeBodyGrid(now, merged)) {
        std::sort(now.begin(), now.end(), [](const BodyBin& a, const BodyBin& b) {
          return a.iz != b.iz ? a.iz < b.iz : a.ix < b.ix;
        });
        merged.reserve(now.size());
        for (const BodyBin& b : now) {
          if (!merged.empty() && merged.back().ix == b.ix && merged.back().iz == b.iz) {
            merged.back().volume += b.volume;
          } else {
            merged.push_back(b);
          }
        }
      }
      Entry& entry = bodies_[id];
      if (entry.frame != 0U && !first) {
        const std::vector<BodyBin>& was = entry.bins;
        const auto lessKey = [](const BodyBin& a, const BodyBin& b) {
          return a.iz != b.iz ? a.iz < b.iz : a.ix < b.ix;
        };
        const auto changes = [&](auto&& visit) {
          std::size_t i = 0;
          std::size_t j = 0;
          while (i < merged.size() || j < was.size()) {
            float delta;
            std::int32_t ix;
            std::int32_t iz;
            if (j >= was.size() || (i < merged.size() && lessKey(merged[i], was[j]))) {
              ix = merged[i].ix;
              iz = merged[i].iz;
              delta = merged[i].volume;
              ++i;
            } else if (i >= merged.size() || lessKey(was[j], merged[i])) {
              ix = was[j].ix;
              iz = was[j].iz;
              delta = -was[j].volume;
              ++j;
            } else {
              ix = merged[i].ix;
              iz = merged[i].iz;
              delta = merged[i].volume - was[j].volume;
              ++i;
              ++j;
            }
            if (std::fabs(delta) > 1.0e-5f && !visit(ix, iz, delta)) {
              return false;
            }
          }
          return true;
        };
        // The old and new footprints usually overlap. When the loose bound fails, count only actual changes
        // before committing either end of the move. A large, nearly stationary hull can still fit.
        if (merged.size() + was.size() > room) {
          std::size_t used = 0;
          if (!changes([&](int, int, float) {
            return ++used <= room;
          })) {
            return false;
          }
        }
        changes([&](int ix, int iz, float delta) {
          emit((static_cast<float>(ix) + 0.5f) * kBodyBin, (static_cast<float>(iz) + 0.5f) * kBodyBin, delta);
          return true;
        });
      }
      entry.bins.swap(merged);
      entry.frame = frame_;
      entry.worked = true;
      entry.known = false; // Remember says from which pose
      return true;
    }

    /**
     * Forgets the bodies that were not updated this frame (out of view, hidden, away from the water).
     */
    void EndFrame()
    {
      for (auto it = bodies_.begin(); it != bodies_.end();) {
        it = it->second.frame != frame_ ? bodies_.erase(it) : std::next(it);
      }
    }

    void Clear()
    {
      bodies_.clear();
    }
    std::size_t Size() const
    {
      return bodies_.size();
    }

  private:
    struct Entry
    {
      std::vector<BodyBin> bins;
      std::uint64_t frame = 0;
      BodyPose pose;
      bool known = false;
      bool worked = false; // `bins` are those of `pose`
    };
    std::unordered_map<const void*, Entry> bodies_;
    std::uint64_t frame_ = 1;
  };
} // namespace moho::water
