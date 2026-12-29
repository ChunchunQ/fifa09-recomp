// FIFA 09: fixes to the game's own shaders on ReGPU (Host::rewriteShader). [fifa09] FIFA 08's two, in this game's
// jumbotron.fxo and nba_crowd_billboard.fxo (data6.big, data/fx). FIFA 07 / 08's [crowdhalf] is not needed: the alpha test's limit is under 0.5 here (27 Dec).
#include "fifa09_shader_fixes.h"

namespace {
// The stadium screens: the picture times a small tile of red, green and blue lamps, repeated over the screen. The game reads
// that tile at a fixed mip level (register LOD, constant 2), so on any screen further away than a few metres one pixel hits
// one lamp by chance: coloured stripes that crawl with the camera instead of the picture (on the console too). From about
// eight pixels a tile on, the lamps now melt into the tile's average: lamps up close, the picture itself from afar.
constexpr uint64_t kBigScreen = 0xfbb29196395099eaull;
// The crowd: small pictures of a supporter on his seat. Their alpha says what to colour with the club's seat colour: 1 = seat,
// 0.5 = supporter; the game compares it with 0.55. In the stands a supporter is a few pixels wide, so nearly every pixel is a mix
// of both and counted as seat: full stands looked like empty red seats. The seat colour now comes in as far as the seat does.
constexpr uint64_t kCrowd = 0xf0ee2d080c271362ull;
}  // namespace

uint32_t Fifa09RewriteShader(uint64_t hash, std::string& hlsl, bool pixel) {
  if (!pixel) return 0;
  if (hash == kCrowd) {
    const std::string from = "((r1.wwww) > 0.0) ? (r1.xyzz) : (r2.xyzz)";
    if (const size_t at = hlsl.find(from); at != std::string::npos)
      hlsl.replace(at, from.size(), "lerp(r2.xyzz, r1.xyzz, saturate(r0.w * 2.0 - 1.0))");
    return 0;
  }
  if (hash != kBigScreen) return 0;
  const size_t at = hlsl.find("t = TFetch(2, float3(r1.z, r1.w, r1.z)");
  const size_t end = at == std::string::npos ? at : hlsl.find(';', at);
  if (end == std::string::npos) return 0;
  hlsl.insert(end + 1, R"(
      const float2 lampsPerPixel = fwidth(r1.zw);
      const float melt = smoothstep(0.12, 0.30, max(lampsPerPixel.x, lampsPerPixel.y));
      if (melt > 0.0)
      {
          float4 mean = 0;
          [unroll] for (int i = 0; i < 16; i++)
              mean += TFetch(2, float3((i % 4 + 0.5) * 0.25, (i / 4 + 0.5) * 0.25, 0), false, false, 2.0, float2(0, 0));
          t = lerp(t, mean / 16.0, melt);
      }
)");
  return 0;
}
