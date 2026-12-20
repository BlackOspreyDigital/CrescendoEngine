#pragma once
#include <crescendo/BaseEntity.hpp>
#include <crescendo/MaterialTextureRole.hpp>

namespace Crescendo {
    struct MaterialTextureBinding {
        const char* key;
        const char* label;
        int CBaseEntity::*id;
        MaterialTextureRole role;
    };

    inline constexpr std::array<MaterialTextureBinding, CBaseEntity::materialTextureSlotCount> materialTextureBindings{{
        {"BaseColor", "Base Color", &CBaseEntity::textureID, MaterialTextureRole::Color},
        {"Normal", "Normal", &CBaseEntity::normalTextureID, MaterialTextureRole::Normal},
        {"MetallicRoughness", "Metallic / Roughness", &CBaseEntity::ormTextureID, MaterialTextureRole::Data},
        {"Occlusion", "Occlusion", &CBaseEntity::occlusionTextureID, MaterialTextureRole::Data},
        {"Emissive", "Emissive", &CBaseEntity::emissiveTextureID, MaterialTextureRole::Color},
        {"Transmission", "Transmission", &CBaseEntity::transmissionTextureID, MaterialTextureRole::Data},
        {"Thickness", "Thickness", &CBaseEntity::thicknessTextureID, MaterialTextureRole::Data},
    }};
}
