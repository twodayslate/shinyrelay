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

// Track DVZIP record boundaries as the upload arrives, without rereading scratch.
class AirDropArchiveFraming {
public:
    void append(const uint8_t *data, size_t size);
    bool atRecordEnd() const { return valid && !headerBytes && !remaining; }
    uint32_t lastRecordOffset() const { return lastRecord; }
    bool hasTerminator() const { return valid && terminated && consumed > 4; }

private:
    uint32_t header = 0;
    uint32_t remaining = 0;
    uint32_t consumed = 0;
    uint32_t lastRecord = 0;
    uint8_t headerBytes = 0;
    bool terminated = false;
    bool valid = true;
};

AirDropArchiveResult AirDropReadArchive(const AirDropArchiveIO &io, uint32_t maxRom);
// Check the terminal CPIO entry in the last DVZIP record. The caller still
// decodes the whole archive and checks the ROM before using any file contents.
AirDropArchiveResult AirDropCheckArchiveTrailer(const AirDropArchiveIO &io);
