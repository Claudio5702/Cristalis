// The game on DarkLauncher (kit\launcher): DarkLauncher owns the window, the settings screen, the
// sound output and the controls, and asks for one picture at a time. The game's own code runs in its
// own thread; these functions pass pictures, sound and buttons between the two. See darklauncher.cpp.
// Only in the build made with CD_DARKLAUNCHER.
#pragma once

#include <cstdint>

// Runs DarkLauncher on this thread; it starts runGuest in a thread of its own. Returns the exit code.
int DarkLauncherMain(int argc, char* argv[], void (*runGuest)());

// From the renderer, once the game has drawn a picture (BGRA rows of pitch bytes): keeps a copy for
// DarkLauncher, then waits until DarkLauncher asks for the next picture. The game is held there
// while DarkLauncher's menu is open.
void DlBridgePresent(const void* pixels, uint32_t width, uint32_t height, uint32_t pitch);
// The size the game should draw at (Picture page, "Internal resolution"), as a multiple of 1280 x 720
// counted in halves: 2 for 1280 x 720, 3 for 1920 x 1080, 4 for 2560 x 1440, 6 for 3840 x 2160.
uint32_t DlBridgeHalves();
// From the renderer, instead of DlBridgePresent: the picture is in a Direct3D 11 texture shared with
// DarkLauncher (its NT handle; DarkLauncher 2.40's dl_picture_shared), width x height. Waits the same way.
void DlBridgePresentShared(void* handle, uint32_t width, uint32_t height);
// From the renderer, after DlBridgePresentShared: what DarkLauncher asked for. 0 to 1: a picture between
// the last one and the game's next, that part of the way, in the same texture, then DlBridgeBetweenDone
// (drawn: false when nothing moved), which waits for what it asks next. Below 0: the game's next one.
float DlBridgeBetween();
void DlBridgeBetweenDone(bool drawn);
// False while DarkLauncher cannot show a shared picture (its own display has no graphics card path yet):
// the renderer gives the pixels meanwhile.
bool DlBridgeSharedWanted();
// The shared texture's handle DarkLauncher was given last: an older texture can go once this is the new one.
void* DlBridgeSharedGiven();
// The game's rumble (XInput's motor speeds, left the heavy one), sent on by DarkLauncher.
void DlBridgeRumble(uint16_t left, uint16_t right);
// The game's controller buttons now (XINPUT_GAMEPAD bits).
uint16_t DlBridgeButtons();
// From the sound mixer: stereo 16-bit frames at 48 kHz. Waits while enough sound is already waiting.
void DlBridgeAudio(const int16_t* samples, uint32_t frames);
// An achievement the game has just unlocked (its id in the game), passed on to DarkLauncher's thread.
void DlBridgeUnlock(uint32_t id);
// DarkLauncher's Achievements page opened over the paused game (the game's "Achievements"), from any
// thread; closed() called once the game runs again. False: it could not (none declared, one waiting).
bool DlBridgeShowAchievements(void (*closed)());
// The game's button pictures (A, B, X, Y and RB in its prompts, 32 x 32) as DarkLauncher draws them for the
// player's device (keys, mouse, PlayStation symbols; on an Xbox controller the game's own): the number
// changes whenever they do, and DlBridgePrompt replaces a picture of the game's it recognises (by its
// texels, 0xAARRGGBB as the texture reads) and says so.
uint32_t DlBridgePromptGeneration();
bool DlBridgePrompt(uint32_t* pixels, uint32_t width, uint32_t height);
// The picture at the proportions of where it is shown ("Fill the screen"): the console's 1280 x 720 with
// extraWidth columns or extraHeight lines more (in its pixels, half on each side; 0, 0: as the console).
void DlBridgeFill(uint32_t& extraWidth, uint32_t& extraHeight);
