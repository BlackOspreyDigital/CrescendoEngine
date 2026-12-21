#pragma once

#include "IO/MaterialLibrary.hpp"
#include <crescendo/BaseEntity.hpp>

namespace Crescendo::MaterialLibraryDetail {
    template<class Visitor>
    void materialFields(Visitor&& field) {
        field("Material", "Albedo", &CBaseEntity::albedoColor);
        field("Material", "Roughness", &CBaseEntity::roughness);
        field("Material", "Metallic", &CBaseEntity::metallic);
        field("Material", "Emission", &CBaseEntity::emission);
        field("Material", "NormalStrength", &CBaseEntity::normalStrength);
        field("Material", "Alpha", &CBaseEntity::alpha);
        field("Material", "AlphaMode", &CBaseEntity::alphaMode);
        field("Material", "AlphaCutoff", &CBaseEntity::alphaCutoff);
        field("Material", "DoubleSided", &CBaseEntity::doubleSided);
        field("Material", "GltfOptics", &CBaseEntity::gltfOptics);
        field("Material", "FastGlass", &CBaseEntity::fastGlass);
        field("Material", "Clearcoat", &CBaseEntity::clearcoat);
        field("Material", "ClearcoatRoughness", &CBaseEntity::clearcoatRoughness);
        field("Material", "Sheen", &CBaseEntity::sheen);
        field("Material", "SpecularWeight", &CBaseEntity::specularWeight);
        field("Material", "SpecularTint", &CBaseEntity::specularTint);
        field("Material", "Subsurface", &CBaseEntity::subsurface);
        field("Material", "Anisotropy", &CBaseEntity::anisotropic);
        field("Material", "OcclusionStrength", &CBaseEntity::occlusionStrength);
        field("Material", "EmissiveRadiance", &CBaseEntity::emissiveRadiance);
        field("Material", "UV1", &CBaseEntity::materialUV1);
        field("Volume", "Transmission", &CBaseEntity::transmission);
        field("Volume", "Thickness", &CBaseEntity::thickness);
        field("Volume", "AttDistance", &CBaseEntity::attenuationDistance);
        field("Volume", "IOR", &CBaseEntity::ior);
        field("Volume", "AttColor", &CBaseEntity::attenuationColor);
    }

    std::string restoreMaterialSnapshot(const nlohmann::json& record, const nlohmann::json& material,
        CBaseEntity& entity, IRenderer& renderer);
}
