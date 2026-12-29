// FIFA 09 PC port, public (offline) build: paths and settings without the NOBK.Online part.
// The NOBK.Online build has a pre-game window, the account sign-in, in-game updates and the F1 SETTINGS tab here
// (not in this repository). This build:
//  - finds the game in <folder of fifa09.exe>\Game (a folder with default.xex) or where --game_data_root points,
//  - keeps saves and the shader cache in <folder of fifa09.exe>\userdata,
//  - reads the settings from fifa09.toml beside the exe (the cvars below; see README.md "Settings"),
//  - uses the ReGPU renderer (rexgpu-regpu.dll beside the exe) when it is there, else the SDK's Xenos renderer.
#pragma once

#include <filesystem>
#include <functional>

struct ImFont;
struct ImFontAtlas;

namespace rex {
struct PathConfig;
struct RuntimeConfig;
class Runtime;
namespace ui { class ImGuiDrawer; }
namespace input { class InputSystem; }
}  // namespace rex

namespace fifa09 {

void SetSetupFonts(ImFont* body, ImFont* title);
void ConfigurePaths(rex::PathConfig& paths);
void LoadUiFonts(ImFontAtlas* atlas, ImFont** body, ImFont** title);
void ApplyStartSettings(rex::RuntimeConfig& config);
rex::PathConfig FinalizePaths(const rex::PathConfig& defaults);
void CreateSetupUi(rex::ui::ImGuiDrawer* drawer, std::function<rex::input::InputSystem*()> input,
                   std::function<void()> quit);
bool SetupUiBlocksInput();
void NotePresent();
// The NOBK.Online build patches the game's texts here (Xbox LIVE -> NOBK.Online, Turkish); nothing in this build.
void ApplyNobkTexts(rex::Runtime* rt, const std::filesystem::path& root);
std::filesystem::path GameRoot();

}  // namespace fifa09
