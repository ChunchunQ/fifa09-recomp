#pragma once
#include <cstdint>
#include <string>
uint32_t Fifa09RewriteShader(uint64_t hash, std::string& hlsl, bool pixel);   // regpu::Host::rewriteShader
// [wide] is this draw a mark over a player (Host::wideFlat, onDraw)
bool Fifa09IsMark(uint64_t vs);
