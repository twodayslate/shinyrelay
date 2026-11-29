#pragma once

#include <cstddef>
#include <cstdint>

struct AirDropArchiveIO {
    void *context;
    // Read up to size bytes. Zero is the normal end of the HTTP body.
    int (*read)(void *context, uint8_t *data, size_t size);
    bool (*beginRom)(void *context, uint32_t size, const char *basename);
    bool (*writeRom)(void *context, const uint8_t *data, size_t size);
};

enum class AirDropArchiveResult { Ok, Invalid, NoMemory };

AirDropArchiveResult AirDropReadArchive(const AirDropArchiveIO &io, uint32_t maxRom);
