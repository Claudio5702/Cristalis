// Xenos GPU command processor interface.
#pragma once

#include "guest.h"

#include <atomic>

// Maps the register block. Returns false on failure.
bool GpuInit();
void GpuInitRingBuffer(uint32_t physicalAddress, uint32_t sizeLog2);
void GpuEnableReadPointerWriteBack(uint32_t physicalAddress);
void GpuSetInterruptCallback(uint32_t callback, uint32_t context);
// Fills the 64-word slot VdSwap is given with a swap packet.
void GpuWriteSwapPacket(uint32_t buffer, uint32_t frontBuffer, uint32_t width, uint32_t height);
uint32_t GpuFrameCount();
// Where every draw of the next frames lands, in the log (tests).
void GpuDrawLog(uint32_t frames);
// The game has moved its ring buffer's write pointer (sub_820F8B30, its only writer): new commands.
void GpuKicked();
// The map's motion drawn between the game's steps, 15 a second (the launcher's "Smooth motion").
extern std::atomic<bool> g_smoothMotion;
// From the renderer, while the game waits: the draws of the picture just shown again (RendererDraw), what
// moves further on its way, part (0 to 1) of the way to the game's next picture. False, and nothing drawn:
// nothing moves in it.
bool GpuDrawBetween(float part);

// Runs a guest function on the calling host thread, creating a guest thread
// block for it on first use. A non-negative processor is written to the PCR as
// the current processor number first. Returns the guest's r3.
uint32_t GuestCall(uint32_t address, uint32_t r3, uint32_t r4, int processor = -1);
