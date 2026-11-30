#pragma once

#include <cstddef>
#include <cstdint>

struct AirDropArchiveIO {
    void *context;
    // Read up to size bytes. Zero is the normal end of the HTTP body.
    int (*read)(void *context, uint8_t *data, size_t size);
    bool (*beginRom)(void *context, uint32_t size, const char *basename);
    bool (*writeRom)(void *context, const uint8_t *data, size_t size);
    // The decoder reads and writes aligned KiB blocks in a separate 32 KiB scratch area.
    int (*readHistory)(void *context, uint32_t offset, uint8_t *data);
    int (*writeHistory)(void *context, uint32_t offset, const uint8_t *data);
};

enum class AirDropArchiveResult { Ok, Invalid, NoMemory };

// Check the DVZIP framing before attempting to decompress an idle upload.
bool AirDropArchiveHasCompleteRecords(uint32_t size, bool (*readHeader)(uint32_t offset, uint8_t *header));
AirDropArchiveResult AirDropReadArchive(const AirDropArchiveIO &io, uint32_t maxRom);
