// Skips the dummy DMA (0 -> 0) that the SDK's DMA calls start on
// channel 0. It moves no data here and only filled the log with unmapped
// accesses. See config/hooks/dq9_arm9.toml for the guest code.
#include "title_hooks.h"

// Before the dummy transfer is set up; true jumps past it.
NDS_TITLE_HOOK bool Dq9SkipDummyDma() { return true; }
