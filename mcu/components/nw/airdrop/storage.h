#pragma once

#include "receiver.h"

#include <cstdint>

struct AirDropGame {
    uint32_t size = 0;
    uint32_t crc = 0;
    uint32_t saveSize = 0;
    bool fitsCartridge = false;
    uint8_t sha[32] = {};
    char title[17] = {};
    char file[64] = {};
};

enum class AirDropSaveResult {
    None, SavedDevice, AlreadyOnDevice, SavedCard, PlayRequested, SavedCartridge, SavedEverDrive,
    NoLibrary, LibraryFull, NoCard, CardReadOnly, LibraryFullNoCard, Failed,
};

AirDropSaveResult AirDropStore(const AirDropGame &game, AirDropDestination destination);
