// FIFA 09: fixes to the game's own shaders on ReGPU (Host::rewriteShader). [fifa09] FIFA 08's two, in this game's
// jumbotron.fxo and nba_crowd_billboard.fxo (data6.big, data/fx). FIFA 07 / 08's [crowdhalf] is not needed: the alpha test's limit is under 0.5 here (27 Dec).
#include "fifa09_shader_fixes.h"

#include "regpu/regpu.h"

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
// The menus' plain fills. On a screen wider than 16:9 the menus stay in the 16:9 middle (Host::wideHud); a fill that reaches the
// screen's edge (the dark layer over a menu's background, fades) goes on to the wider screen's edge. Not a bright one: the white under the
// opening video would stand beside it.
constexpr uint64_t kMenuFill = 0xc8d8fe9212aec12cull;
// The marks over the players (chosen player, off-screen arrows) and the radar, one picture a draw. The game places the marks with
// the match camera, which is as wide as the screen (src/fifa09_wide.cpp): they are where they belong and only their own width is
// narrowed; the radar and its dots go to the 16:9 middle with the rest of the menus.
constexpr uint64_t kMarks = 0x6a92785719e69132ull;
constexpr uint32_t kMarksTag = 1;
}  // namespace

uint32_t Fifa09RewriteShader(uint64_t hash, std::string& hlsl, bool pixel) {
  if (!pixel) {
    if (hash != kMenuFill && hash != kMarks) return 0;
    const std::string head = "void GuestVS(uint vindex, out float4 opos, out float4 o[16], out float4 opts)\n{";
    const size_t at = hlsl.find(head);
    const size_t end = at == std::string::npos ? at : hlsl.find("\n}", at);
    if (end == std::string::npos) return 0;
    if (hash == kMenuFill) {
      hlsl.insert(end, "\n    if (abs(opos.x) >= 0.99 * abs(opos.w)) opos.x = dot(o[0].xyz, 1.0) < 1.5 ? opos.x / vwide.x : clamp(opos.x, -abs(opos.w), abs(opos.w));");
      return 0;
    }
    hlsl.insert(end, R"(
    if (vuser[0].x > 0.0)
    {
        float middle = 0;
        [unroll] for (int i = 0; i < 4; i++) middle += VFetch(95, float((vindex & ~3u) + uint(i)), 5, 0, 37, true, false).x * 0.25;
        opos.x += (r2.x - middle) * vc[0].z * (vuser[0].x - 1.0);
    })");
    return kMarksTag;
  }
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

// A mark over a player, not the radar: by the picture's size (the pitch is 256x128, in Be A Pro 256x256; its dots 16x16).
bool Fifa09IsMark(uint64_t vs) {
  if (vs != kMarks) return false;
  const uint32_t size = regpu::DrawRegister(0x4802);
  const uint32_t width = (size & 0x1FFF) + 1;
  return width > 16 && width < 256;
}
