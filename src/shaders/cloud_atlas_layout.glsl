const int cloudAtlasTileCount = 3;
const int cloudAtlasTileSize = 256;
const float cloudAtlasMaxMip = 4.0;
const float cloudAtlasHalfExtent = 3200.0;
const float cloudAtlasTexelMeters = 2.0 * cloudAtlasHalfExtent / float(cloudAtlasTileSize);

vec2 cloudTileUV(vec2 position) {
    return position * (0.5 / cloudAtlasHalfExtent) + 0.5;
}

vec2 cloudAtlasUV(vec2 tileUV, int layer) {
    return vec2((tileUV.x + float(layer)) / float(cloudAtlasTileCount), tileUV.y);
}
