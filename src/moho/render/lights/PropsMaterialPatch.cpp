// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lights/PropsMaterialPatch.h"

#include <cstddef>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DDeviceResources.h"

namespace moho::lights
{
  int ren_PropsGgx = 0;

  static TConVar<int> gTConVar_ren_PropsGgx(
    "ren_PropsGgx",
    "Props and trees (mesh.fx NormalMappedPS: NormalMappedAlpha, UndulatingNormalMappedAlpha) take the sun's GGX "
    "highlight and a roughness-filtered environment reflection as units do (1); 0 FAF's Phong lobe. mesh.fx is built "
    "again when it changes (Direct3D 11, 12, Vulkan)",
    &ren_PropsGgx
  );

  namespace
  {
    bool gBuilt = false;
    bool gBuiltWanted = false;

    /**
     * The GGX lobe of the sun and the filtered environment reflection, as PBR() (mesh.fx) computes them, for a surface
     * whose only material input is the gloss of the specular map.
     */
    constexpr const char* kPropsCode = R"HLSL(
// ---- FAF props material (PropsMaterialPatch.cpp, ren_PropsGgx, #512): PBR()'s sun lobe and filtered reflection ----
void ScfaPropsGgx(float3 n, float3 viewDirection, float4 specular, float shadow, inout float3 phongAdditive, inout float3 phongMultiplicative)
{
    float3 v = normalize(viewDirection);
    float roughness = saturate(1.0 - specular.g * 0.8);   // the gloss of the specular map, never a perfect mirror
    float3 l = sunDirection;
    float3 h = normalize(v + l);
    float nDotL = max(dot(n, l), 0.0);
    float nDotV = abs(dot(n, v)) + 0.001;
    float3 F = FresnelSchlick(max(dot(h, v), 0.0), float3(0.04, 0.04, 0.04));
    float NDF = NormalDistribution(n, h, roughness);
    float G = GeometrySmith(n, nDotV, l, roughness);
    float3 reflected = PI * NDF * G * F / (4.0 * nDotV * nDotL + 0.0001);
    phongAdditive = reflected * nDotL * sunDiffuse * lightMultiplier * shadow;
    // the environment as PBR() reads it: the mip of the roughness (texCUBEgrad, as texCUBElod is not there)
    float scale = exp2(roughness * 10.0);
    float3 env = texCUBEgrad(environmentSampler, reflect(-v, n), float3(scale / 256, 0, 0), float3(0, scale / 256, 0));
    phongMultiplicative = float3(2 * env * specular.r);
}
)HLSL";

    std::size_t CountIn(
      const std::string& text,
      const std::string& needle,
      const std::size_t from,
      const std::size_t to
    )
    {
      std::size_t n = 0;
      for (std::size_t p = text.find(needle, from); p != std::string::npos && p < to; p = text.find(needle, p + 1)) {
        ++n;
      }
      return n;
    }
  } // namespace

  PropsPatchResult PatchPropsMaterial(
    std::string& source
  )
  {
    PropsPatchResult result;
    const std::string head = "float4 NormalMappedPS( NORMALMAPPED_VERTEX vertex,";
    const std::string phong = "float3 phongMultiplicative = float3( 2 * environment * specular.r);";
    const std::string lightLine =
      "float3 light = ComputeLight( dotLightNormal, ComputeShadow( vertex.shadow, hiDefShadows));";
    const std::size_t begin = source.find(head);
    if (begin == std::string::npos || source.find(head, begin + 1) != std::string::npos) {
      result.error = "NormalMappedPS not found exactly once";
      return result;
    }
    const std::size_t end = source.find("\n}", begin);
    if (
      end == std::string::npos || CountIn(source, phong, begin, end) != 1 ||
      CountIn(source, lightLine, begin, end) != 1 || source.find("ScfaPropsGgx") != std::string::npos
    ) {
      result.error = "the Phong lines of NormalMappedPS not found exactly once";
      return result;
    }
    const std::size_t phongAt = source.find(phong, begin);
    const std::size_t lightAt = source.find(lightLine, begin);
    if (lightAt < phongAt) {
      result.error = "the light line of NormalMappedPS comes before its Phong lines";
      return result;
    }
    std::string text = source;
    // the shadow is read once, for the sun term and the GGX lobe
    text.replace(
      lightAt,
      lightLine.size(),
      // props and trees only: the units of medium fidelity (Unit_MedFidelity) draw with NormalMappedPS too, with
      // maskAlbedo set; they keep their cheaper path (#512 item 5). maskAlbedo is a uniform: the branch compiles away.
      "float scfaShadow = ComputeShadow( vertex.shadow, hiDefShadows);\n"
      "    if (!maskAlbedo) { ScfaPropsGgx(normal, vertex.viewDirection, specular, scfaShadow, phongAdditive, "
      "phongMultiplicative); }\n"
      "    float3 light = ComputeLight( dotLightNormal, scfaShadow);"
    );
    text.insert(begin, std::string(kPropsCode) + "\n");
    source = std::move(text);
    result.patched = true;
    return result;
  }

  bool PropsGgxWanted()
  {
    return ren_PropsGgx != 0;
  }

  void SetPropsGgxBuilt(
    const bool wanted
  )
  {
    gBuilt = true;
    gBuiltWanted = wanted;
  }

  bool ApplyPropsGgxLive()
  {
    if (!gBuilt || PropsGgxWanted() == gBuiltWanted) {
      return false;
    }
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
    if (resources == nullptr) {
      return false;
    }
    gBuiltWanted = PropsGgxWanted(); // first: a failed rebuild must not repeat every frame
    const bool rebuilt = static_cast<CD3DDeviceResources*>(resources)->ReloadEffectNamed("mesh");
    scfa::Logf(
      "Props material: mesh.fx rebuilt %s the GGX patch (%s)",
      gBuiltWanted ? "with" : "without",
      rebuilt ? "ok" : "the effect could not be rebuilt"
    );
    return rebuilt;
  }
} // namespace moho::lights
