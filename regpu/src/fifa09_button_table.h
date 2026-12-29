// Made by tools/py/make_button_table.py: the boxes of the letters in FIFA 09's button pictures. No picture data.
#pragma once
enum Shape : uint8_t { Face, Text, Stick, Guide, Disc, Plain };   // Disc: a coloured round button (A B X Y), its box is the whole disc; Plain: an oval button without a sign
struct Item { const char* key; const char* ps; int16_t x0, y0, x1, y1; bool dark; Shape shape; bool turned; };   // turned: x and y swapped
constexpr Item kItems[] = {
    { "a", "cross", 2, 2, 22, 22, true, Disc, false },
    { "b", "circle", 2, 2, 22, 22, true, Disc, false },
    { "x", "square", 2, 2, 22, 22, true, Disc, false },
    { "y", "triangle", 2, 2, 22, 22, true, Disc, false },
    { "start", "options", 6, 9, 16, 18, true, Face, true },
    { "start", "options", 28, 9, 38, 19, false, Face, true },
    { "back", "share", 5, 8, 16, 18, false, Face, true },
    { "back", "share", 28, 8, 38, 17, true, Face, true },
    { "left_shoulder", "L1", 4, 10, 17, 27, true, Text, true },
    { "left_shoulder", "L1", 24, 10, 37, 27, false, Text, true },
    { "right_shoulder", "R1", 4, 4, 17, 23, true, Text, true },
    { "right_shoulder", "R1", 24, 4, 37, 23, false, Text, true },
    { "left_trigger", "L2", 7, 9, 19, 24, true, Text, true },
    { "left_trigger", "L2", 32, 9, 45, 24, false, Text, true },
    { "right_trigger", "R2", 7, 5, 19, 21, true, Text, true },
    { "right_trigger", "R2", 32, 5, 45, 21, false, Text, true },
    { "lstick_press", "L3", 8, 12, 21, 29, true, Text, true },
    { "lstick_press", "L3", 33, 12, 47, 29, false, Text, true },
    { "rstick_press", "R3", 8, 11, 21, 30, true, Text, true },
    { "rstick_press", "R3", 34, 11, 47, 30, false, Text, true },
    { "guide", "house", 5, 5, 23, 23, true, Guide, false },
    { "guide", "house", 32, 4, 50, 22, false, Guide, false },
    { "lstick_press", "L3", 2, 11, 15, 28, true, Text, true },
    { "lstick_press", "L3", 28, 11, 41, 28, false, Text, true },
    { "rstick_press", "R3", 2, 10, 15, 29, false, Text, true },
    { "rstick_press", "R3", 28, 10, 41, 29, true, Text, true },
    { "ls", "L", 7, 18, 24, 31, false, Stick, false },
    { "ls", "L", 37, 18, 54, 31, true, Stick, false },
    { "ls", "L", 6, 18, 23, 31, true, Stick, false },
    { "ls", "L", 35, 18, 52, 31, false, Stick, false },
    { "ls", "L", 8, 6, 21, 23, false, Stick, true },
    { "ls", "L", 38, 6, 51, 23, true, Stick, true },
    { "ls", "L", 8, 7, 21, 24, true, Stick, true },
    { "ls", "L", 37, 7, 50, 24, false, Stick, true },
    { "ls", "L", 9, 16, 22, 33, true, Stick, true },
    { "ls", "L", 39, 16, 52, 33, false, Stick, true },
    { "ls", "L", 8, 16, 21, 33, true, Stick, true },
    { "ls", "L", 37, 16, 50, 33, false, Stick, true },
    { "ls", "L", 7, 9, 24, 22, true, Stick, false },
    { "ls", "L", 37, 9, 54, 22, false, Stick, false },
    { "ls", "L", 18, 16, 31, 33, true, Stick, true },
    { "ls", "L", 68, 16, 81, 33, false, Stick, true },
    { "rs", "R", 6, 18, 25, 31, true, Stick, false },
    { "rs", "R", 36, 18, 55, 31, false, Stick, false },
    { "rs", "R", 5, 18, 24, 31, true, Stick, false },
    { "rs", "R", 34, 18, 53, 31, false, Stick, false },
    { "rs", "R", 8, 5, 21, 24, false, Stick, true },
    { "rs", "R", 38, 5, 51, 24, true, Stick, true },
    { "rs", "R", 8, 6, 21, 25, true, Stick, true },
    { "rs", "R", 37, 6, 50, 25, false, Stick, true },
    { "rs", "R", 9, 15, 22, 34, true, Stick, true },
    { "rs", "R", 39, 15, 52, 34, false, Stick, true },
    { "rs", "R", 8, 15, 21, 34, false, Stick, true },
    { "rs", "R", 37, 15, 50, 34, true, Stick, true },
    { "rs", "R", 6, 9, 25, 22, true, Stick, false },
    { "rs", "R", 36, 9, 55, 22, false, Stick, false },
    { "rs", "R", 18, 15, 31, 34, true, Stick, true },
    { "rs", "R", 68, 15, 81, 34, false, Stick, true },
    { "left_shoulder", "L1", 4, 10, 17, 27, false, Text, true },
    { "right_shoulder", "R1", 24, 4, 37, 23, true, Text, true },
    { "left_shoulder", "L1", 44, 10, 57, 27, true, Text, true },
    { "right_shoulder", "R1", 64, 4, 77, 23, false, Text, true },
    { "left_trigger", "L2", 9, 6, 24, 19, false, Text, false },
    { "left_trigger", "L2", 37, 7, 52, 19, true, Text, false },
    { "right_trigger", "R2", 5, 32, 21, 45, true, Text, false },
    { "right_trigger", "R2", 33, 32, 49, 45, false, Text, false },
    { "guide", "", 190, 128, 244, 167, false, Plain, false },
    { "guide", "", 95, 141, 125, 184, false, Plain, false },
};
struct Picture { uint16_t width, height; uint64_t hash; uint16_t first, count; };
constexpr Picture kPictures[] = {
    { 32, 32, 0x4101282CF5666639ull, 0, 1 },   // a
    { 32, 32, 0xA1C9C6301F508F75ull, 1, 1 },   // b
    { 32, 32, 0x5CF130BABDA170EAull, 2, 1 },   // x
    { 32, 32, 0x712E04B93D570125ull, 3, 1 },   // y
    { 44, 32, 0x09672C395DA862E9ull, 4, 2 },   // start
    { 44, 32, 0xC2E66F2767EE212Bull, 6, 2 },   // select
    { 40, 32, 0x72434B2A6A740D0Full, 8, 2 },   // lb
    { 40, 32, 0x2A5DB3F2E1DD4C5Full, 10, 2 },   // rb
    { 52, 32, 0xF9BA4D227B717E5Aull, 12, 2 },   // lt
    { 52, 32, 0x32DE0972F01F2656ull, 14, 2 },   // rt
    { 52, 40, 0x6C29B4018B14D86Dull, 16, 2 },   // l3
    { 52, 40, 0x0D11F9B5496766CFull, 18, 2 },   // r3
    { 56, 32, 0xEA94B55E7ADA6033ull, 20, 2 },   // hud
    { 52, 40, 0x33E16FF81EEFF896ull, 22, 2 },   // las
    { 52, 40, 0x30D290C2034F1127ull, 24, 2 },   // ras
    { 60, 40, 0xFB244FA1A7593279ull, 26, 2 },   // las_u
    { 60, 52, 0xB2ED743794388D57ull, 28, 2 },   // las_ud
    { 60, 40, 0xA7D1BE0BAA67A13Eull, 30, 2 },   // las_r
    { 60, 32, 0xF42CA59A4C348DE6ull, 32, 2 },   // las_none
    { 60, 52, 0x872D8DF2A708B7D2ull, 34, 2 },   // las_lr
    { 60, 40, 0xAA08C1B481709EA0ull, 36, 2 },   // las_l
    { 60, 40, 0xEAD6A5E256F9356Bull, 38, 2 },   // las_d
    { 100, 52, 0x057275821DF7851Full, 40, 2 },   // las_all
    { 60, 40, 0x1532BD8C58873C4Bull, 42, 2 },   // ras_u
    { 60, 52, 0xB518FA1D1072CABFull, 44, 2 },   // ras_ud
    { 60, 40, 0x24A47D98FA5233BFull, 46, 2 },   // ras_r
    { 60, 32, 0x23EA426596B69721ull, 48, 2 },   // ras_none
    { 60, 52, 0x6BCE3A4A00F680F8ull, 50, 2 },   // ras_lr
    { 60, 40, 0x4B402A83A533A42Aull, 52, 2 },   // ras_l
    { 60, 40, 0x3798EEC87E17D25Aull, 54, 2 },   // ras_d
    { 100, 52, 0x2A7771A54FE52543ull, 56, 2 },   // ras_all
    { 80, 32, 0xD819111E3FCD3569ull, 58, 4 },   // lbrb
    { 56, 52, 0x4776DB751317ECD0ull, 62, 4 },   // ltrt
    { 436, 248, 0x860739C8F0FFA860ull, 66, 1 },   // pad
    { 340, 328, 0xF5A42352E3F9C5A0ull, 67, 1 },   // pad, turned
};
