#pragma once
#include <crescendo/Planet.hpp>

namespace Crescendo::Voxel {
    // The private preview module shares the public planet definition so the
    // preview generator and future chunked terrain cannot drift in schema.
    using VoxelSettings = Crescendo::PlanetDefinition;
}
