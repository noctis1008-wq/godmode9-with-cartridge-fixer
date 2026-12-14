#pragma once

#include "common.h"

// Advanced save recovery (Pokemon X/Y/OR/AS cart save -> Checkpoint "main")
bool AsrIsCandidate(const char* path);
u32 AdvancedSaveRecovery(const char* path);
