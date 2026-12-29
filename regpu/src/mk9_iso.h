// MK9: the files of a game given as a disc image (.iso), read in place (mk9_boot_screen.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Mk9IsoFile
{
    std::string name; // lower case, "/" between folders: "asset/startup.xxx"
    uint64_t offset;  // in the image
    uint32_t size;
};

// Every file of the image; false when it is not an Xbox 360 game image.
bool Mk9IsoFiles(const std::wstring& iso, std::vector<Mk9IsoFile>& files);
