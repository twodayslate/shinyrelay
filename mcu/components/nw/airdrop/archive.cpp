#include "archive.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

extern "C" {
#include "cf_inflate.h"
}

namespace {

constexpr uint32_t RecordSize = 128 * 1024;
constexpr uint32_t StoredFlag = 0x80000000u;

uint32_t be32(const uint8_t *p)
{
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

bool octal(const uint8_t *p, size_t count, uint32_t &value)
{
    value = 0;
    while (count--) {
        if (*p < '0' || *p > '7' || value > UINT32_MAX / 8) return false;
        value = value * 8 + (*p++ - '0');
    }
    return true;
}

struct Cpio {
    const AirDropArchiveIO &io;
    uint32_t maxRom;
    enum class Stage { Header, Name, Data, Done } stage = Stage::Header;
    uint8_t field[256]{};
    size_t used = 0;
    size_t need = 76;
    uint32_t total = 0;
    uint32_t fileSize = 0;
    uint32_t mode = 0;
    bool foundRom = false;
    bool currentRom = false;

    bool nextField()
    {
        used = 0;
        if (stage == Stage::Header) {
            if (memcmp(field, "070707", 6) || !octal(field + 18, 6, mode) ||
                !octal(field + 65, 11, fileSize)) return false;
            uint32_t nameSize;
            if (!octal(field + 59, 6, nameSize) || nameSize < 2 || nameSize > sizeof field) return false;
            stage = Stage::Name;
            need = nameSize;
            return true;
        }

        if (field[need - 1] || memchr(field, 0, need - 1)) return false;
        const char *name = reinterpret_cast<const char *>(field);
        if (strcmp(name, "TRAILER!!!") == 0) {
            stage = Stage::Done;
            return fileSize == 0 && foundRom;
        }
        const char *base = strrchr(name, '/');
        base = base ? base + 1 : name;
        const char *ext = strrchr(base, '.');
        currentRom = (mode & 0170000) == 0100000 && strncmp(base, "._", 2) != 0 &&
                     ext && (!strcasecmp(ext, ".gb") || !strcasecmp(ext, ".gbc"));
        if (currentRom) {
            if (foundRom || fileSize < 32768 || fileSize > maxRom || !io.beginRom(io.context, fileSize, base))
                return false;
            foundRom = true;
        } else if (fileSize && strncmp(base, "._", 2) != 0) {
            return false;
        }
        need = fileSize ? fileSize : 76;
        stage = fileSize ? Stage::Data : Stage::Header;
        return true;
    }

    bool feed(const uint8_t *data, size_t length)
    {
        if (length > maxRom + 128 * 1024 - total) return false;
        total += length;
        while (length) {
            if (stage == Stage::Done) {
                return std::all_of(data, data + length, [](uint8_t byte) { return byte == 0; });
            }
            const size_t take = std::min(length, need - used);
            if (stage == Stage::Data) {
                if (currentRom && !io.writeRom(io.context, data, take)) return false;
            } else {
                memcpy(field + used, data, take);
            }
            data += take;
            length -= take;
            used += take;
            if (used != need) continue;
            if (stage == Stage::Data) {
                used = 0;
                need = 76;
                stage = Stage::Header;
            } else if (!nextField()) {
                return false;
            }
        }
        return true;
    }
};

struct CpioTrailer {
    static constexpr size_t HeaderSize = 76;
    static constexpr size_t SuffixSize = HeaderSize + sizeof("TRAILER!!!") - 1;
    uint8_t suffix[SuffixSize]{};
    size_t written = 0;
    size_t zeros = 0;

    void feed(const uint8_t *data, size_t size)
    {
        while (size--) {
            const uint8_t byte = *data++;
            if (!byte) {
                ++zeros;
                continue;
            }
            for (size_t count = std::min(zeros, SuffixSize); count; --count)
                suffix[written++ % SuffixSize] = 0;
            zeros = 0;
            suffix[written++ % SuffixSize] = byte;
        }
    }

    bool complete() const
    {
        if (!zeros || written < SuffixSize) return false;
        uint8_t tail[SuffixSize];
        for (size_t i = 0; i < SuffixSize; ++i) tail[i] = suffix[(written + i) % SuffixSize];
        return !memcmp(tail, "070707", 6) &&
               std::all_of(tail + 6, tail + HeaderSize, [](uint8_t byte) { return byte >= '0' && byte <= '7'; }) &&
               !memcmp(tail + 59, "00001300000000000", 17) &&
               !memcmp(tail + HeaderSize, "TRAILER!!!", 10);
    }
};

struct Decoder {
    const AirDropArchiveIO &io;
    Cpio cpio;
    CpioTrailer *trailer;
    // Keep the DEFLATE state on the receiver task's stack. A full TLS record
    // can occupy the largest heap block while this state is in use.
    cf_infl_t inflate;
    cf_infl_history_t *history = nullptr;
    uint32_t a = 1;
    uint32_t b = 0;

    Decoder(const AirDropArchiveIO &io, uint32_t maxRom, CpioTrailer *trailer = nullptr)
        : io(io), cpio{io, maxRom}, trailer(trailer) {}

    ~Decoder()
    {
        free(history);
    }

    bool reserveWindow()
    {
        if (history) return true;
#ifdef ESP_PLATFORM
        history = static_cast<cf_infl_history_t *>(heap_caps_malloc(sizeof *history, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
#else
        history = static_cast<cf_infl_history_t *>(malloc(sizeof *history));
#endif
        if (!history) return false;
        history->read = readWindow;
        history->write = writeWindow;
        return true;
    }

    bool readExact(uint8_t *dst, size_t length)
    {
        while (length) {
            const int count = io.read(io.context, dst, length);
            if (count <= 0 || static_cast<size_t>(count) > length) return false;
            length -= count;
            dst += count;
        }
        return true;
    }

    bool output(const uint8_t *data, size_t size)
    {
        if (!trailer) return cpio.feed(data, size);
        trailer->feed(data, size);
        return true;
    }

    AirDropArchiveResult readRecord(uint32_t header)
    {
        using Result = AirDropArchiveResult;
        uint8_t buffer[512];
        const uint32_t size = header & ~StoredFlag;
        if (!size || size > RecordSize + 1024) return Result::Invalid;
        if (header & StoredFlag) {
            if (size > RecordSize) return Result::Invalid;
            for (uint32_t remaining = size; remaining;) {
                const size_t take = std::min<size_t>(remaining, sizeof buffer);
                if (!readExact(buffer, take) || !output(buffer, take)) return Result::Invalid;
                remaining -= take;
            }
        } else {
            if (size < 7 || !readExact(buffer, 2) ||
                (buffer[0] & 15) != 8 || (buffer[0] >> 4) > 7 ||
                ((buffer[0] << 8) | buffer[1]) % 31 || (buffer[1] & 0x20)) return Result::Invalid;
            if (!reserveWindow()) return Result::NoMemory;
            a = 1;
            b = 0;
            if (cf_inflate_stream(&inflate, readDeflate, emitDeflate, this, size - 6, history, RecordSize) ||
                !readExact(buffer, 4) || be32(buffer) != ((b << 16) | a)) return Result::Invalid;
        }
        return Result::Ok;
    }

    static int readDeflate(void *context, uint32_t, uint8_t *dst, uint32_t size)
    {
        return static_cast<Decoder *>(context)->readExact(dst, size) ? 0 : -1;
    }

    static int readWindow(void *context, uint32_t offset, uint8_t *data)
    {
        const auto &io = static_cast<Decoder *>(context)->io;
        return io.readHistory(io.context, offset, data);
    }

    static int writeWindow(void *context, uint32_t offset, const uint8_t *data)
    {
        const auto &io = static_cast<Decoder *>(context)->io;
        return io.writeHistory(io.context, offset, data);
    }

    static int emitDeflate(void *context, const uint8_t *data, uint32_t size)
    {
        auto &self = *static_cast<Decoder *>(context);
        for (uint32_t i = 0; i < size; ++i) {
            self.a += data[i];
            if (self.a >= 65521) self.a -= 65521;
            self.b += self.a;
            if (self.b >= 65521) self.b -= 65521;
        }
        return self.output(data, size) ? 0 : -1;
    }
};

} // namespace

void AirDropArchiveFraming::append(const uint8_t *data, size_t size)
{
    while (size && valid) {
        if (remaining) {
            const size_t take = std::min<size_t>(size, remaining);
            remaining -= take;
            data += take;
            size -= take;
            consumed += take;
            continue;
        }
        if (terminated) {
            valid = false;
            return;
        }
        header = (header << 8) | *data++;
        --size;
        ++consumed;
        if (++headerBytes != 4) continue;
        terminated = !header;
        if (!terminated) lastRecord = consumed - 4;
        remaining = header & ~StoredFlag;
        valid = terminated || (remaining && remaining <= ((header & StoredFlag) ? RecordSize : RecordSize + 1024));
        header = 0;
        headerBytes = 0;
    }
}

AirDropArchiveResult AirDropReadArchive(const AirDropArchiveIO &io, uint32_t maxRom)
{
    using Result = AirDropArchiveResult;
    Decoder decoder{io, maxRom};
    uint8_t buffer[4];
    int count = io.read(io.context, buffer, 1);
    while (count == 1) {
        if (!decoder.readExact(buffer + 1, 3)) return Result::Invalid;
        const uint32_t header = be32(buffer);
        if (header == 0) {
            if (io.read(io.context, buffer, 1) != 0) return Result::Invalid;
            count = 0;
            break;
        }
        const auto result = decoder.readRecord(header);
        if (result != Result::Ok) return result;
        count = io.read(io.context, buffer, 1);
    }
    return count == 0 && decoder.cpio.stage == Cpio::Stage::Done ? Result::Ok : Result::Invalid;
}

AirDropArchiveResult AirDropCheckArchiveTrailer(const AirDropArchiveIO &io)
{
    using Result = AirDropArchiveResult;
    CpioTrailer trailer;
    Decoder decoder{io, 0, &trailer};
    uint8_t header[4];
    if (!decoder.readExact(header, sizeof header)) return Result::Invalid;
    const auto result = decoder.readRecord(be32(header));
    if (result != Result::Ok) return result;
    if (!trailer.complete()) return Result::Invalid;
    const int count = io.read(io.context, header, 1);
    if (count == 0 || (count == 1 && decoder.readExact(header + 1, 3) &&
                       be32(header) == 0 && io.read(io.context, header, 1) == 0)) return Result::Ok;
    return Result::Invalid;
}
