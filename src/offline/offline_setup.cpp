// FIFA 09 PC port, public (offline) build: see offline_setup.h.
#include "offline_setup.h"

#include <cstdlib>
#include <string>
#include <system_error>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/rex_app.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// The settings the ReGPU glue (regpu/src/regpu_graphics_system.cpp) reads by name. Change them in fifa09.toml.
REXCVAR_DEFINE_STRING(fifa09_render, "auto", "Fifa09", "Render resolution: auto, 720p, 1080p, 1440p or 4k");
REXCVAR_DEFINE_STRING(fifa09_wide, "full", "Fifa09", "Screens wider than 16:9: full (the whole screen, a wider view) or 16:9 (between black bars)");
REXCVAR_DEFINE_INT32(fifa09_msaa, 1, "Fifa09", "Anti-aliasing (MSAA) samples per pixel: 1 (off), 2, 4 or 8 (ReGPU)");
REXCVAR_DEFINE_INT32(fifa09_frame_rate, 60, "Fifa09", "Frame rate limit: 30, 60, 120, 144, 165, 180 or 240");
REXCVAR_DEFINE_BOOL(fifa09_vsync, true, "Fifa09", "VSync: the screen's refresh rate caps the frame rate");
REXCVAR_DEFINE_BOOL(fifa09_show_fps, false, "Fifa09", "Frames per second in the top right corner");
REXCVAR_DEFINE_STRING(fifa09_upscaler, "off", "Fifa09",
                      "Upscaling: off, dlaa, dlss_quality, dlss_balanced, dlss_performance (NVIDIA), fsr_native, fsr_quality, fsr_balanced, fsr_performance (AMD)");
REXCVAR_DEFINE_STRING(fifa09_neural, "off", "Fifa09",
                      "DLSS 5 neural rendering: off, on (fast model) or full (nvngx_dlssnr.dll beside the exe, NVIDIA RTX)");
REXCVAR_DEFINE_STRING(fifa09_framegen, "off", "Fifa09", "Frame generation: off, fsr or dlss (their runtimes beside the exe)");
REXCVAR_DEFINE_STRING(fifa09_button_icons, "auto", "Fifa09", "Buttons in the game's menus: auto (keys), xbox, ps or kb");
REXCVAR_DEFINE_STRING(fifa09_game_path, "", "Fifa09", "The game files: a folder with default.xex (empty: <exe folder>\\Game)");

namespace fifa09 {
namespace {
std::filesystem::path g_root;

std::string Utf8(const std::filesystem::path& p) {
  const auto u8 = p.u8string();
  return std::string(u8.begin(), u8.end());
}

bool HasGame(const std::filesystem::path& p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p / "default.xex", ec);
}

// What the ReGPU glue (regpu/src/fifa09_button_icons.cpp) paints on the game's buttons: "xbox", "ps" or "kb:<button>=<key>;..."
void SetButtonIcons() {
#if defined(_WIN32)
  const std::string mode = REXCVAR_GET(fifa09_button_icons);
  std::string env = mode == "ps" ? "ps" : "xbox";
  if (mode == "kb" || (mode == "auto" && rex::cvar::Query<bool>("mnk_mode"))) {
    env = "kb:";
    for (const char* id : {"lstick_up", "lstick_down", "lstick_left", "lstick_right", "a", "b", "x", "y", "left_trigger", "right_trigger",
                           "left_shoulder", "right_shoulder", "lstick_press", "rstick_press", "start", "back"}) {
      const std::string keys = rex::cvar::Query<std::string>(std::string("keybind_") + id);   // "Semicolon,Space": the first one is shown
      env += std::string(id) + "=" + keys.substr(0, keys.find(',')) + ";";
    }
  }
  SetEnvironmentVariableA("MK9_BUTTON_ICONS", env.c_str());
#endif
}
}  // namespace

void SetSetupFonts(ImFont*, ImFont*) {}
void LoadUiFonts(ImFontAtlas*, ImFont** body, ImFont** title) {
  if (body) *body = nullptr;   // ImGui's own font
  if (title) *title = nullptr;
}

void ConfigurePaths(rex::PathConfig& paths) {
  g_root = rex::filesystem::GetExecutableFolder();
  if (paths.game_data_root.empty()) {   // --game_data_root on the command line wins
    std::filesystem::path game = std::filesystem::u8path(std::string(REXCVAR_GET(fifa09_game_path)));
    if (!HasGame(game)) game = g_root / "Game";
    paths.game_data_root = game;
  }
  if (rex::cvar::Query<std::string>("user_data_root").empty()) paths.user_data_root = g_root / "userdata";
  if (rex::cvar::Query<std::string>("cache_root").empty()) paths.cache_root = paths.user_data_root / "cache";
  // ReGPU reads its cache folder from these cvars
  rex::cvar::SetFlagByName("user_data_root", Utf8(paths.user_data_root));
  rex::cvar::SetFlagByName("cache_root", Utf8(paths.cache_root));
}

void ApplyStartSettings(rex::RuntimeConfig& config) {
#if defined(_WIN32)
  _putenv_s("REGPU_NO_OVERLAY", "1");   // ReGPU's shader compiler panel stays off
  std::error_code ec;
  const bool regpu = std::filesystem::exists(rex::filesystem::GetExecutableFolder() / "rexgpu-regpu.dll", ec);
  if (regpu && (config.gpu_plugin.empty() || config.gpu_plugin == "regpu")) {
    config.gpu_plugin = "regpu";
    rex::cvar::SetFlagByName("gpu_plugin", "regpu");
    rex::cvar::SetFlagByName("gpu_backend", "d3d12");
  }
#endif
  SetButtonIcons();
  if (config.gpu_plugin.empty()) config.gpu_plugin = "xenos";
  REXLOG_INFO("[fifa09] offline build: renderer {}", config.gpu_plugin);
}

rex::PathConfig FinalizePaths(const rex::PathConfig& defaults) {
  rex::PathConfig paths = defaults;
  if (!HasGame(paths.game_data_root))
    REXLOG_ERROR("[fifa09] no default.xex in {}: put the game's files there (README.md)", Utf8(paths.game_data_root));
  else
    REXLOG_INFO("[fifa09] game files: {}", Utf8(paths.game_data_root));
  rex::cvar::SetFlagByName("fifa09_game_path", Utf8(paths.game_data_root));
#if defined(_WIN32)
  // the ReGPU glue's first-start shader search reads the game from here
  SetEnvironmentVariableW(L"FIFA09_GAME_DIR", paths.game_data_root.wstring().c_str());
#endif
  return paths;
}

void CreateSetupUi(rex::ui::ImGuiDrawer*, std::function<rex::input::InputSystem*()>, std::function<void()>) {}
bool SetupUiBlocksInput() { return false; }
void NotePresent() {}
void ApplyNobkTexts(rex::Runtime*, const std::filesystem::path&) {}
std::filesystem::path GameRoot() { return std::filesystem::u8path(std::string(REXCVAR_GET(fifa09_game_path))); }

}  // namespace fifa09
