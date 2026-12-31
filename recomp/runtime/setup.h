// First-launch setup. See setup.cpp.
#pragma once

#include <filesystem>

// Asks for the folder of the player's own copy of the game and copies it to
// <gameFolder>\game. Returns false if the player gave up or it failed.
bool RunFirstTimeSetup(const std::filesystem::path& programFolder, const std::filesystem::path& gameFolder);
// --prepare: the same without a window or a question, for RecompLauncher. source: the console's package,
// its folder, or a folder holding default.xex; empty: only looks whether the game is there. Returns the
// exit code.
int PrepareGame(const std::filesystem::path& source, const std::filesystem::path& gameFolder);
