// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/water/WaterMeshFeed.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/math/QuaternionMath.h"
#include "moho/mesh/Mesh.h"
#include "moho/mesh/MeshBatchKey.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/SScmFile.h"
#include "moho/terrain/water/HullDisplacement.h"
#include "moho/terrain/water/HullFoot.h"
#include "moho/terrain/water/HullOutline.h"
#include "moho/terrain/water/WaterHull.h"
#include "moho/terrain/water/WaterOcean.h"
#include "moho/terrain/water/WaterSimParams.h"
#include "moho/terrain/water/WaterSimulation.h"

/**
 * What the meshes of the frame do to the water (docs/graphics/WATER_SIMULATION.md, "Sources"): the hulls under way
 * leave wakes, every body with a volume pushes the water by it. Render only: nothing here reads or changes game state.
 */
namespace moho::water
{
  static int ren_WaterBodyHold = 5;

  bool UseWaterSourceMask()
  {
    return ren_WaterBodyHold >= 5;
  }

  static TConVar<int> gTConVar_ren_WaterBodyHold(
    "ren_WaterBodyHold",
    "Wave simulation, bodies in the water: 0 works out every body every frame, 1 skips still bodies, 2 also waits "
    "for a new body or LOD to move, 3 sums compact footprints in a grid, 4 feeds moving bodies in turn on water "
    "steps, 5 (the default) lets each tile skip batches of sources that cannot reach it. Render only.",
    &ren_WaterBodyHold
  );

  namespace
  {
    /**
     * Wreckage is a crowd of small low boxes after a fight: no body worth the room in the simulation's source list.
     */
    bool IsWreckage(
      const MeshLOD& lod
    )
    {
      // Not every LOD the renderer batches has a blueprint behind it (the engine makes some itself, for shields and the
      // like): no blueprint, no name to read.
      const RMeshBlueprintLOD* const blueprintLod = lod.lodBlueprintCopy.get();
      if (blueprintLod == nullptr) {
        return false;
      }
      char shader[64] = {};
      std::strncpy(shader, blueprintLod->mShaderName.c_str(), sizeof(shader) - 1);
      for (char* c = shader; *c != 0; ++c) {
        *c = static_cast<char>(std::tolower(static_cast<unsigned char>(*c)));
      }
      return std::strstr(shader, "wreck") != nullptr;
    }

    /**
     * Units and buildings are what a body in the water is: the material of a bucket that draws into the sun shadow map
     * (the render stage has the depth bit and a depth technique is defined, the gate of MeshRenderer::RenderDepth).
     */
    bool IsSolidBody(
      MeshLOD& lod
    )
    {
      MeshMaterial& material = lod.mat;
      if (!material.mDepthTechniqueResolved && (material.mShaderIndex < 0 || (material.mShaderIndex & 1) != 0)) {
        // The shadow pass may never have run for this material at the current zoom.
        // This lookup also caches the depth technique for materials the ray scene does not trace.
        (void)MeshMaterialTraced(material);
      }
      return material.mShaderIndex >= 0 && (material.mShaderIndex & 1) != 0 && material.mDepthTechniqueResolved &&
        material.mDepthTechnique.size() != 0;
    }

    /**
     * The wake of every hull under way (what it does to the water is the shared model of WaterHull.h; the arms of the V
     * are points it leaves in the water, so the state lives here, per mesh instance).
     */
    std::unordered_map<const MeshInstance*, water::HullWake> gHulls;
    float gWakePurge = 0.0f;

    void PurgeHulls()
    {
      const float now = water::SimTime();
      if (gHulls.size() > 64 && now - gWakePurge > 5.0f) {
        gWakePurge = now;
        for (auto it = gHulls.begin(); it != gHulls.end();) {
          it = (it->second.Empty() || now - it->second.NewestBorn() > 12.0f) ? gHulls.erase(it) : std::next(it);
        }
      }
    }

    void FeedSource(
      const float x,
      const float z,
      const float radius,
      const float push,
      const float foam
    )
    {
      water::SimAddSource(x, z, radius, push, foam, true);
    }

    /**
     * The waterline outline of the hull of a mesh LOD (HullOutline.h), once per model file: the wake is drawn from
     * where the hull meets the water.
     */
    const water::HullProfile& OutlineOf(
      const MeshLOD& lod
    )
    {
      struct Entry
      {
        std::uint32_t vertexCount = 0;
        water::HullProfile profile;
      };
      static std::unordered_map<const SScmFile*, Entry> sCache;
      static const water::HullProfile sNone;
      const SScmFile* const file = lod.res ? lod.res->mFile.get() : nullptr;
      if (file == nullptr || file->mVertexCount == 0U || file->mVertexCount > 400000U) {
        return sNone;
      }
      const auto found = sCache.find(file);
      if (found != sCache.end() && found->second.vertexCount == file->mVertexCount) {
        return found->second.profile;
      }
      const SScmVertex* const vertices = scm_file::GetVertices(*file);
      Entry entry;
      entry.vertexCount = file->mVertexCount;
      entry.profile =
        water::ComputeHullProfile(file->mVertexCount, [&](const std::size_t i, float& x, float& y, float& z) {
        x = vertices[i].mLocalPositionX;
        y = vertices[i].mLocalPositionY;
        z = vertices[i].mLocalPositionZ;
      });
      return (sCache[file] = entry).profile;
    }

    struct Waterline
    {
      bool alongZ = true;
      float lo = 0.f;
      float hi = 0.f;
      float half[32]{};
    };

    /**
     * Intersect the model triangles once, including the span between their two
     * crossing edges. Deck, aerials and guns tell little about the waterline.
     */
    Waterline SliceWaterline(
      const SScmFile& mesh,
      const HullFoot& foot
    )
    {
      Waterline result;
      const auto* v = scm_file::GetVertices(mesh);
      const auto* ix = scm_file::GetIndices(mesh);
      if (!v || !ix)
        return result;
      result.alongZ = foot.nz * foot.cellZ >= foot.nx * foot.cellX;
      const auto edges = [&](auto visit) {
        for (std::size_t k = 0; k + 2 < mesh.mIndexCount; k += 3) {
          float a[2]{}, b[2]{};
          int count = 0;
          for (std::uint32_t i = 0; i < 3 && count < 2; ++i) {
            const auto j0 = ix[k + i], j1 = ix[k + (i + 1) % 3];
            if (j0 >= mesh.mVertexCount || j1 >= mesh.mVertexCount)
              continue;
            const auto& p = v[j0];
            const auto& q = v[j1];
            if ((p.mLocalPositionY < 0.f) == (q.mLocalPositionY < 0.f))
              continue;
            const float mix = p.mLocalPositionY / (p.mLocalPositionY - q.mLocalPositionY);
            const float x = p.mLocalPositionX + mix * (q.mLocalPositionX - p.mLocalPositionX);
            const float z = p.mLocalPositionZ + mix * (q.mLocalPositionZ - p.mLocalPositionZ);
            if (!std::isfinite(x + z))
              continue;
            a[count] = result.alongZ ? z : x;
            b[count] = result.alongZ ? x : z;
            ++count;
          }
          if (count == 2)
            visit(a[0], b[0], a[1], b[1]);
        }
      };
      float lo = 1.e25f, hi = -1.e25f;
      edges([&](float a, float, float b, float) {
        lo = std::min(lo, std::min(a, b));
        hi = std::max(hi, std::max(a, b));
      });
      if (!(hi - lo > 0.001f))
        return result;
      result.lo = lo;
      result.hi = hi;
      edges([&](float a, float p, float b, float q) {
        if (a > b) {
          std::swap(a, b);
          std::swap(p, q);
        }
        const auto cell = [&](float x) {
          return std::clamp(static_cast<int>((x - lo) * 32.f / (hi - lo)), 0, 31);
        };
        for (int i = cell(a), end = cell(b); i <= end; ++i) {
          const float x = lo + (i + 0.5f) * (hi - lo) / 32.f;
          const float f = std::clamp((x - a) / std::max(b - a, 0.00001f), 0.f, 1.f);
          result.half[i] = std::max(result.half[i], std::fabs(p + (q - p) * f));
        }
      });
      return result;
    }

    struct FootEntry
    {
      std::uint32_t vertexCount = 0;
      water::HullFoot foot;
      bool sliced = false;
      Waterline waterline{};
    };

    std::unordered_map<const SScmFile*, FootEntry>& Feet()
    {
      static std::unordered_map<const SScmFile*, FootEntry> sCache;
      return sCache;
    }

    /**
     * The model file of a mesh LOD that can have a foot, else null.
     */
    const SScmFile* FootFile(
      const MeshLOD& lod
    )
    {
      const SScmFile* const file = lod.res ? lod.res->mFile.get() : nullptr;
      if (file == nullptr || file->mVertexCount < 4U || file->mVertexCount > 60000U || file->mIndexCount < 6U) {
        return nullptr;
      }
      return file;
    }

    /**
     * The foot of a model file if it was worked out already, else null.
     */
    const water::HullFoot* KnownFoot(
      const SScmFile* const file
    )
    {
      const auto found = Feet().find(file);
      return found != Feet().end() && found->second.vertexCount == file->mVertexCount ? &found->second.foot : nullptr;
    }

    /**
     * The volume of the columns of a model file (HullFoot.h), worked out once.
     */
    const water::HullFoot& FootOf(
      const SScmFile* const file
    )
    {
      if (const water::HullFoot* const known = KnownFoot(file); known != nullptr) {
        return *known;
      }
      const SScmVertex* const vertices = scm_file::GetVertices(*file);
      const std::uint16_t* const indices = scm_file::GetIndices(*file);
      FootEntry entry;
      entry.vertexCount = file->mVertexCount;
      entry.foot = water::ComputeHullFoot(file->mVertexCount, [&](const std::size_t i, float& x, float& y, float& z) {
        x = vertices[i].mLocalPositionX;
        y = vertices[i].mLocalPositionY;
        z = vertices[i].mLocalPositionZ;
      }, file->mIndexCount / 3U, [&](const std::size_t t, std::uint32_t& a, std::uint32_t& b, std::uint32_t& c) {
        a = indices[t * 3U];
        b = indices[t * 3U + 1U];
        c = indices[t * 3U + 2U];
      });
      if (water::SimDiagnostics()) {
        int cells = 0;
        float lo = 1.0e30f, hi = -1.0e30f;
        for (int j = 0; j < entry.foot.nz; ++j) {
          for (int i = 0; i < entry.foot.nx; ++i) {
            const int k = j * water::kFootMax + i;
            if (entry.foot.has[k]) {
              ++cells;
              lo = std::min(lo, entry.foot.bottom[k]);
              hi = std::max(hi, entry.foot.top[k]);
            }
          }
        }
        scfa::Logf(
          "WaterSim body foot: %d vertices, %u indices, grid %d x %d, %d cells, valid %d, model height %.2f .. %.2f, "
          "cell %.2f x %.2f",
          static_cast<int>(file->mVertexCount),
          file->mIndexCount,
          entry.foot.nx,
          entry.foot.nz,
          cells,
          entry.foot.valid ? 1 : 0,
          lo,
          hi,
          entry.foot.cellX,
          entry.foot.cellZ
        );
      }
      return (Feet()[file] = entry).foot;
    }

    /**
     * The bins of the body in this pose, in the order BodyBins makes them.
     */
    void BinsOf(
      const water::HullFoot& foot,
      const water::BodyPose& pose,
      std::vector<water::BodyBin>& bins
    )
    {
      const moho::math::Quaternionf orientation{pose.values[3], pose.values[4], pose.values[5], pose.values[6]};
      moho::math::Vector3f rows[3]{};
      QuatToMatrix(&orientation, rows);
      bins.clear();
      water::BodyBins(
        foot,
        pose.values[0],
        pose.values[1],
        pose.values[2],
        pose.values[7],
        pose.values[8],
        pose.values[9],
        pose.values[10],
        [&rows](const float x, const float y, const float z, float& wx, float& wy, float& wz) {
        // MultQuadVec's sums, with the matrix made once for the body
        wx = z * rows[0].z + (y * rows[0].y + x * rows[0].x);
        wy = z * rows[1].z + (y * rows[1].y + x * rows[1].x);
        wz = z * rows[2].z + (y * rows[2].y + x * rows[2].x);
      },
        bins
      );
    }

    water::BodyTracker& Bodies()
    {
      static water::BodyTracker sBodies;
      return sBodies;
    }

    water::BodyMoves& Moves()
    {
      static water::BodyMoves sMoves;
      return sMoves;
    }

    /**
     * Keep water touching a visible hull even at a standstill. The stern
     * responds to an earlier, slower history of pressure than the bow.
     */
    struct Flow
    {
      const SScmFile* file = nullptr;
      float last = 0, x = 0, z = 0, sign = 1;
      float pressure = 0, bow = 0, slip = 0, yaw = 0, contact = 0;
      bool seen = false;
    };

    auto& Flows()
    {
      static std::unordered_map<const MeshInstance*, Flow> sFlows;
      return sFlows;
    }

    /**
     * Rotation changes the normal velocity at a shoulder. It must not turn
     * the hull's length into its apparent beam when the heading changes.
     */
    void RegisterBow(
      const MeshInstance& instance,
      const SScmFile* file,
      const BodyMove& move
    )
    {
      const auto& q = move.pose.values;
      const float speed2 = move.vx * move.vx + move.vz * move.vz;
      if (!(speed2 >= 0.f && speed2 < 1600.f && std::fabs(q[1] - q[10]) < 0.27f && InBowView(q[0], q[2])))
        return;
      const auto found = Feet().find(file);
      if (found == Feet().end())
        return;
      auto& entry = found->second;
      if (!entry.sliced) {
        entry.waterline = SliceWaterline(*file, entry.foot);
        entry.sliced = true;
      }
      const auto& shape = entry.waterline;
      const float length = (shape.hi - shape.lo) * (shape.alongZ ? q[9] : q[7]);
      if (!(length > 1.2f && length < 46.f))
        return;
      const moho::math::Vector3f axis = shape.alongZ ? moho::math::Vector3f{0, 0, 1} : moho::math::Vector3f{1, 0, 0};
      moho::math::Vector3f heading{}, now{}, was{};
      MultQuadVec(&heading, &axis, &instance.curOrientation);
      MultQuadVec(&now, &axis, &instance.startTransform.orient_);
      MultQuadVec(&was, &axis, &instance.endTransform.orient_);
      const float axial = move.vx * heading.x + move.vz * heading.z;
      const float norm2 = heading.x * heading.x + heading.z * heading.z;
      if (!(norm2 > 0.92f))
        return;
      const float time = SimTime();
      auto& flow = Flows()[&instance];
      const float dx = flow.x - q[0], dz = flow.z - q[2];
      if (flow.file != file || flow.last > time || time - flow.last > 0.55f || dx * dx + dz * dz > 9.f) {
        flow = Flow{};
        flow.last = time;
        flow.file = file;
      }
      const float dt = std::clamp(time - flow.last, 0.f, 0.13f);
      flow.seen = true;
      flow.last = time;
      flow.x = q[0];
      flow.z = q[2];
      if (std::fabs(axial) > 0.30f)
        flow.sign = std::copysign(1.f, axial);
      const float factor = flow.sign / std::sqrt(norm2);
      const float hx = factor * heading.x, hz = factor * heading.z;
      const float lead = (flow.sign > 0.f ? shape.hi : -shape.lo) * (shape.alongZ ? q[9] : q[7]);
      const auto width = [&](int i) {
        return shape.half[flow.sign > 0.f ? 31 - i : i] * (shape.alongZ ? q[7] : q[9]);
      };
      float beam = 0.f;
      for (int i = 0; i < 19; ++i)
        beam = std::max(beam, width(i));
      if (!(lead > 0.f && beam > 0.09f && beam < length * 0.40f))
        return;
      const float fore = (width(2) + 2.f * width(3) + width(4)) * 0.25f;
      const float shoulder = (width(8) + 2.f * width(9) + width(10)) * 0.25f;
      const float turn = 10.f * (was.x * now.z - was.z * now.x);
      const float speed = std::max(std::sqrt(speed2), 0.55f);
      const float lateral = -hz * move.vx + hx * move.vz;
      if (!std::isfinite(turn + lateral))
        return;
      const float run = (axial * axial) / (speed2 + 0.76f * length);
      const float slip = std::clamp((lateral + turn * lead) / speed, -0.82f, 0.82f);
      const float yaw = std::clamp(turn * length / speed, -1.5f, 1.5f);
      const auto follow = [dt](float& v, float goal, float interval) {
        v += (goal - v) * (-std::expm1(-dt / interval));
      };
      follow(flow.pressure, run, run > flow.pressure ? 0.17f : 0.27f);
      follow(flow.bow, flow.pressure, flow.pressure > flow.bow ? 0.12f : 0.24f);
      follow(flow.slip, slip, 0.17f);
      follow(flow.yaw, yaw, 0.21f);
      follow(flow.contact, 1.f, 0.14f);
      const float mid = (width(15) + width(17) + width(19)) / 3.f;
      const float aft = (width(24) + width(25) + width(26)) / 3.f;
      const float end = (width(29) + width(30) + width(31)) / 3.f;
      NoteWetBow(
        WetBow{
          q[0] + lead * hx,
          q[2] + lead * hz,
          hx,
          hz,
          length,
          fore,
          shoulder,
          beam,
          flow.bow,
          flow.slip,
          flow.yaw,
          q[10],
          mid,
          aft,
          end,
          flow.contact
        }
      );
    }

    bool Displace(const water::BodyMove& move, std::size_t room);

    /**
     * Every body with a mesh pushes the water by its volume (HullFoot.h, WaterBody.h): the volume of its columns below
     * the surface is put into the bins of the world and what changed since the last frame goes to the simulation: a.
     */
    bool AddWaterBody(
      const MeshInstance& instance,
      const MeshLOD& lod,
      const float waterElevation
    )
    {
      if (water::SimBodyScale() <= 0.0f) {
        return false;
      }
      const SScmFile* file = FootFile(lod);
      if (file == nullptr) {
        return false;
      }
      if (instance.isHidden != 0) {
        return true;
      }
      const float radius = instance.sphere.Radius;
      const float cy = instance.sphere.Center.y;
      if (!std::isfinite(radius) || !(radius > 0.4f) || radius > 80.0f || !std::isfinite(cy)) {
        return true;
      }
      if (!(cy - radius < waterElevation + 0.5f && cy + radius > waterElevation - 8.0f)) {
        return true; // nowhere near the surface: nothing to push
      }
      const moho::math::Vector3f position = instance.interpolatedPosition;
      moho::math::Quaternionf orientation = instance.curOrientation;
      const float norm = orientation.w * orientation.w + orientation.x * orientation.x + orientation.y * orientation.y +
        orientation.z * orientation.z;
      if (!std::isfinite(position.x + position.y + position.z) || !(norm > 0.5f) || !(norm < 1.5f)) {
        return true;
      }
      float sx = instance.scale.x;
      float sy = instance.scale.y;
      float sz = instance.scale.z;
      if (!(sx > 0.0f && sy > 0.0f && sz > 0.0f && std::isfinite(sx + sy + sz))) {
        sx = sy = sz = instance.uniformScale > 0.0f ? instance.uniformScale : 1.0f;
      }
      // The distant UEF frigate, for instance, ends at the waterline. Use the resident hull for its foot only.
      // Keeping the same file as the near view also keeps the previous pose across the zoom.
      const MeshLOD* const first =
        instance.mesh && !instance.mesh->lods.empty() ? instance.mesh->lods.front() : nullptr;
      if (
        first != nullptr && first != &lod && first->res &&
        MissingHullDraft(lod.res->mBounds.Min.y, first->res->mBounds.Min.y, first->res->mBounds.Max.y)
      ) {
        if (const SScmFile* const hull = FootFile(*first); hull != nullptr) {
          file = hull;
        }
      }
      if (const water::HullFoot* const known = KnownFoot(file); known != nullptr && !known->valid) {
        return false;
      }
      // A body that has not moved since the last frame has the bins it had (every delta would be zero): it is only
      // kept.
      water::BodyPose pose;
      pose.values[0] = position.x;
      pose.values[1] = position.y;
      pose.values[2] = position.z;
      pose.values[3] = orientation.w;
      pose.values[4] = orientation.x;
      pose.values[5] = orientation.y;
      pose.values[6] = orientation.z;
      pose.values[7] = sx;
      pose.values[8] = sy;
      pose.values[9] = sz;
      pose.values[10] = waterElevation;
      pose.shape = file;
      const water::HullFoot& foot = FootOf(file);
      if (!foot.valid) {
        return false;
      }
      water::BodyMove move{&instance, &foot, pose, radius, cy - waterElevation};
      // A tick of travel, independent of the frame rate and the number of steps a ship waited in the queue.
      // Leave sinking bodies and impacts on the ordinary displacement path.
      if (
        std::fabs(position.y - waterElevation) < 0.5f &&
        std::fabs(instance.startTransform.pos_.y - instance.endTransform.pos_.y) < 0.05f
      ) {
        move.vx = 10.f * (instance.startTransform.pos_.x - instance.endTransform.pos_.x);
        move.vz = 10.f * (instance.startTransform.pos_.z - instance.endTransform.pos_.z);
      }
      RegisterBow(instance, file, move);
      if (ren_WaterBodyHold != 0 && Bodies().Hold(&instance, pose)) {
        return true;
      }
      if (ren_WaterBodyHold >= 2 && Bodies().SeeFirst(&instance, pose)) {
        return true;
      }

      if (ren_WaterBodyHold >= 4) {
        Moves().Add(move);
        return true;
      }
      return Displace(move, SIZE_MAX);
    }

    bool Displace(
      const water::BodyMove& move,
      const std::size_t room
    )
    {
      const water::HullFoot& foot = *move.foot;
      const water::BodyPose& pose = move.pose;
      static std::vector<water::BodyBin> bins; // render thread only
      if (const water::BodyPose* const earlier = Bodies().EarlierPose(move.id); earlier != nullptr) {
        // it moved for the first time since it came into view: what it took up before, then the change from it
        const water::BodyPose was = *earlier;
        BinsOf(foot, was, bins);
        Bodies().Update(move.id, bins, [](float, float, float) {}, true, ren_WaterBodyHold >= 3);
        Bodies().Remember(move.id, was);
      }
      BinsOf(foot, pose, bins);
      if (water::SimDiagnostics()) {
        static int sCounter = 0;
        if ((++sCounter % 40) == 0) {
          scfa::Logf(
            "WaterSim body: radius %.2f, scale %.2f %.2f %.2f, foot %d x %d, bins %d, centre height above the water "
            "%.2f",
            move.radius,
            pose.values[7],
            pose.values[8],
            pose.values[9],
            foot.nx,
            foot.nz,
            static_cast<int>(bins.size()),
            move.height
          );
        }
      }
      const auto wake = water::HullWakeResponse(foot, pose.values[7], pose.values[9], move.vx, move.vz);
      const float push = water::kBodyPush * water::SimBodyScale() * wake.push;
      const float foamScale = water::SimBodyFoamScale();
      const auto emit = [&](const float x, const float z, const float delta) {
        // (a bin of the world is a unit of ground: the volume that came or went is the height of the water it raises
        // there)
        const float dx = x - pose.values[0];
        const float dz = z - pose.values[2];
        const float out = wake.Offset(dx, dz);
        const float foam = wake.Foam(dx, dz, delta) * foamScale;
        water::SimAddSource(x + out * wake.sideX, z + out * wake.sideZ, water::kBodyRadius, push * delta, foam, true);
      };
      if (!Bodies().Update(move.id, bins, emit, false, ren_WaterBodyHold >= 3, room)) {
        return false;
      }
      Bodies().Remember(move.id, pose);
      return true;
    }

    /**
     * Units standing in the water leave a wake: a disc at the unit that pushes the water in proportion to how fast it
     * moves (docs/graphics/LIGHTING_V2.md).
     */
    void AddWaterSource(
      const MeshInstance& instance,
      const MeshLOD& lod,
      const float waterElevation
    )
    {
      if (instance.isHidden != 0) {
        return;
      }
      const float radius = instance.sphere.Radius;
      const float cy = instance.sphere.Center.y;
      const bool log = water::SimDiagnostics();
      // (the member called startTransform is the later one, the one called endTransform the earlier: measured with the
      // recorder, tools/waterrec.py headings, a hull sailing along +x had its heading from end minus start pointing to
      // -x, and the whole wake was mirrored)
      const float dx = instance.startTransform.pos_.x - instance.endTransform.pos_.x;
      const float dz = instance.startTransform.pos_.z - instance.endTransform.pos_.z;
      const float speed = std::sqrt(dx * dx + dz * dz) * 10.0f; // per tick, ten ticks a second
      const auto note = [&](const char* const verdict) {
        static int sBudget = 300;
        static std::unordered_set<int> sSeen;
        const int key = static_cast<int>(radius * 4.0f) * 4096 + static_cast<int>(std::min(speed, 60.0f) * 4.0f) * 4 +
          (verdict[0] == 's' ? 1 : 0);
        if (log && sBudget > 0 && std::isfinite(speed) && speed >= 0.4f && sSeen.insert(key).second) {
          --sBudget;
          scfa::Logf(
            "WaterSim wake mesh: radius %.2f, centre %.2f above the water, speed %.2f: %s",
            radius,
            cy - waterElevation,
            speed,
            verdict
          );
        }
      };
      if (
        !std::isfinite(radius) || !(radius > 0.4f) || radius > 40.0f || !std::isfinite(cy) ||
        !std::isfinite(instance.sphere.Center.x) || !std::isfinite(instance.sphere.Center.z)
      ) {
        note("rejected: radius or centre");
        return;
      }
      if (!(cy - radius * 0.6f < waterElevation + 0.4f && cy > waterElevation - 0.25f * radius - 0.3f)) {
        note(
          "rejected: not at the surface"
        ); // a body whose middle is under water (a submarine, an amphibious unit on the sea bed) moves no waves
        return;
      }
      const float weight = water::SimSourceWeight();
      if (!(weight > 0.0f)) {
        return; // the game is paused: a hull under way pushes nothing
      }
      if (!std::isfinite(speed) || speed < 0.4f) {
        PurgeHulls();
        const auto found = gHulls.find(&instance);
        if (found != gHulls.end()) {
          found->second.Stamp(
            water::SimTime(), weight, water::SimWakeScale(), water::kHullFoam * water::SimFoamScale(), FeedSource
          ); // a hull that has stopped: the arms it left go on spreading and fading
        }
        return;
      }
      note("source");
      // A hull pushes the water up at its bow and leaves a trough behind it: a pair of discs of opposite sign along the
      // heading (a single push piles a mound that follows the ship), and the wash of the propellers behind. The size
      // follows the hull: the height of the waves grows with its radius (0.45 units at a radius of 8: a battleship;
      // 0.13 at 2.6: a frigate; next to nothing for a hover tank) and with its speed, the discs widen with it. The push
      // for that height comes from the measured response of the simulation: a disc of R cells raises the water by about
      // (2.5 + 0.8 R) times its push (ships of radius 0.6, 2.6, 3.4 and 8 sailing the test bay;
      // docs/graphics/LIGHTING_V2.md).
      const float length = std::sqrt(dx * dx + dz * dz);
      const float hx = dx / length;
      const float hz = dz / length;
      // The extents of the hull along and across its heading (the oriented box of the mesh): a round hull is as wide as
      // it is long, a destroyer is a fifth as wide. The bow wave is an arc of lumps across the beam (one for a slender
      // ship, up to five for a broad one), the trough and the wash behind it are as wide, and foam runs along the
      // sides.
      float halfLength = radius * 0.7f;
      float halfBeam = radius * 0.7f;
      {
        // (boundsValid is the stale flag of the swept box, not a flag that the oriented box is good: the box is rebuilt
        // with the interpolated stance)
        float along = 0.0f;
        float across = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
          const float extent = instance.box.Extent[axis];
          const float ax = instance.box.Axis[axis].x;
          const float az = instance.box.Axis[axis].z;
          along += extent * std::fabs(ax * hx + az * hz);
          across += extent * std::fabs(-ax * hz + az * hx);
        }
        if (std::isfinite(along) && std::isfinite(across) && along > 0.3f && across > 0.15f) {
          halfLength = along;
          halfBeam = across;
        }
      }
      water::SimRecordHull(
        instance.sphere.Center.x, instance.sphere.Center.z, hx, hz, speed, halfLength, halfBeam, radius
      );
      PurgeHulls();
      water::HullState state;
      // the hull as it meets the water, from the mesh: the model axis it is longest along, turned into the world and
      // the heading (a hull sails bow first)
      const water::HullProfile& profile = OutlineOf(lod);
      if (profile.valid) {
        const moho::math::Vector3f axisModel =
          profile.axis == 0 ? moho::math::Vector3f{1.0f, 0.0f, 0.0f} : moho::math::Vector3f{0.0f, 0.0f, 1.0f};
        moho::math::Vector3f axisWorld{};
        MultQuadVec(&axisWorld, &axisModel, &instance.startTransform.orient_);
        const float along = axisWorld.x * hx + axisWorld.z * hz;
        const float modelHalf = 0.5f * (profile.hi - profile.lo);
        if (std::fabs(along) > 0.6f && modelHalf > 0.05f) {
          float scale = instance.uniformScale > 0.0f ? instance.uniformScale : 1.0f;
          if (!(std::fabs(scale * modelHalf - halfLength) < 0.35f * halfLength)) {
            scale = halfLength /
              modelHalf; // the box and the mesh disagree on the scale: the box is what was measured in the world
          }
          state.halfLength = scale * modelHalf;
          float widest = 0.0f;
          for (int b = 0; b < water::kOutlineBins; ++b) {
            const int source = along > 0.0f
              ? water::kOutlineBins - 1 - b
              : b; // the bow is at the high end of the axis when the axis points the way the ship sails
            state.outline[b] = scale * profile.width[source];
            widest = std::max(widest, state.outline[b]);
          }
          state.outlined = true;
          halfBeam = std::max(widest, 0.15f);
          halfLength = state.halfLength;
        }
      }
      state.x = instance.sphere.Center.x;
      state.z = instance.sphere.Center.z;
      state.hx = hx;
      state.hz = hz;
      state.speed = speed;
      state.halfLength = halfLength;
      state.halfBeam = halfBeam;
      state.radius = radius;
      state.foamScale = water::kHullFoam * water::SimFoamScale();
      gHulls[&instance].Move(state, water::SimTime(), weight, water::SimWakeScale(), FeedSource);
    }
  } // namespace

  void FeedWaterFromMeshes(
    MeshRenderer& renderer
  )
  {
    Moves().BeginFrame();
    for (auto& item : Flows())
      item.second.seen = false;
    float seaLevel = 0.0f;
    // Water that comes to rest forgets the hulls too: back in view, they are taken as they stand then.
    if (!SimWaterLevel(seaLevel) || !SimTakesPushes()) {
      Bodies().Clear();
      gHulls.clear();
      Flows().clear();
      return;
    }
    const bool wakes = SimHullWaves();
    if (!wakes) {
      // Forget the old wake arms. EndFrame drops the unvisited body poses so switching back on starts fresh.
      gHulls.clear();
      Flows().clear();
    }
    Bodies().BeginFrame();
    for (const MeshBatchBucket& bucket : renderer.meshes) {
      MeshLOD* const lod = bucket.first.mLod;
      // A recycled bucket can sit empty over a released mesh (see MeshRenderer.cpp, RecycleBatchBuckets): skip it
      // before touching its LOD. A bucket with instances got its LOD from this frame's MeshRenderer::Batch, which skips
      // an instance whose ComputeLOD is null, so the key of a non-empty bucket names a live LOD.
      if (bucket.second.empty() || lod == nullptr || !IsSolidBody(*lod) || IsWreckage(*lod)) {
        continue; // units and buildings: what casts a shadow is a body in the water
      }
      for (const MeshInstance* const instance : bucket.second) {
        if (instance == nullptr) {
          continue;
        }
        // The water where the instance stands: the one level of a map without water bodies, a lake's, a polder's or the
        // sea's with them (a hull does not straddle two levels). A place with no water (ashore, a dry polder) moves
        // nothing.
        float level = 0.0f;
        if (
          !std::isfinite(instance->sphere.Center.x + instance->sphere.Center.z) ||
          !SimLevelAt(instance->sphere.Center.x, instance->sphere.Center.z, level)
        ) {
          continue;
        }
        // a hull at the surface keeps the ocean's lift off it (WaterOcean.h), moving or not
        if (instance->isHidden == 0) {
          const float radius = instance->sphere.Radius;
          const float cy = instance->sphere.Center.y;
          if (radius > 0.4f && radius < 40.0f && cy - radius < level + 0.5f && cy + radius > level) {
            OceanNoteHull(instance->sphere.Center.x, instance->sphere.Center.z, radius);
          }
        }
        // Keep the ocean from lifting through a hull even when neither wake model should push the water.
        if (wakes && !AddWaterBody(*instance, *lod, level)) {
          AddWaterSource(*instance, *lod, level);
        }
      }
    }
    Bodies().EndFrame();
    for (auto it = Flows().begin(); it != Flows().end();) {
      if (!it->second.seen)
        it = Flows().erase(it);
      else
        ++it;
    }
  }

  void FeedWaterBodyStep()
  {
    // Every tile of the GPU grid scans the list, even far from the fleet. Limit that work as well as the
    // upload. A single large body may use the whole remaining buffer when it has the first turn.
    const std::size_t initial = SimSourceRoom();
    constexpr std::size_t budget = 2048U;
    Moves().TakeStep([=](const BodyMove& move) {
      const std::size_t left = SimSourceRoom();
      const std::size_t used = initial - left;
      if (used >= budget || left == 0U) {
        return false;
      }
      return Displace(move, used == 0U ? left : std::min(left, budget - used));
    });
  }
} // namespace moho::water
