#include "../archive.h"
#include "cf_inflate.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <zlib.h>

using Bytes = std::vector<uint8_t>;

static void addEntry(Bytes &archive, const char *name, unsigned mode, const Bytes &data)
{
    char header[77];
    const size_t nameSize = strlen(name) + 1;
    assert(snprintf(header, sizeof header, "070707%06o%06o%06o%06o%06o%06o%06o%011o%06o%011o",
                    0u, 0u, mode, 0u, 0u, 1u, 0u, 0u, unsigned(nameSize), unsigned(data.size())) == 76);
    archive.insert(archive.end(), header, header + 76);
    archive.insert(archive.end(), name, name + nameSize);
    archive.insert(archive.end(), data.begin(), data.end());
}

static void appendLength(Bytes &destination, uint32_t length)
{
    for (int shift = 24; shift >= 0; shift -= 8) destination.push_back(length >> shift);
}

static Bytes encode(const Bytes &archive, bool compressed)
{
    Bytes encoded;
    for (size_t offset = 0; offset < archive.size(); offset += 131072) {
        const size_t count = std::min<size_t>(131072, archive.size() - offset);
        if (compressed) {
            unsigned long size = compressBound(count);
            Bytes record(size);
            assert(compress(record.data(), &size, archive.data() + offset, count) == Z_OK);
            appendLength(encoded, size);
            encoded.insert(encoded.end(), record.begin(), record.begin() + size);
        } else {
            appendLength(encoded, 0x80000000u | count);
            encoded.insert(encoded.end(), archive.begin() + offset, archive.begin() + offset + count);
        }
    }
    return encoded;
}

static AirDropArchiveFraming frame(const Bytes &body)
{
    AirDropArchiveFraming framing;
    for (size_t pos = 0; pos < body.size(); pos += 11)
        framing.append(body.data() + pos, std::min<size_t>(11, body.size() - pos));
    return framing;
}

struct Fixture {
    const Bytes &body;
    Bytes rom;
    size_t offset = 0;
    uint32_t declared = 0;
    std::string basename;
    uint8_t history[CF_INFL_STREAM_WINDOW];
    bool failHistoryRead = false;
    size_t historyReads = 0;

    static int read(void *context, uint8_t *data, size_t size)
    {
        auto &f = *static_cast<Fixture *>(context);
        const size_t count = std::min({size, f.body.size() - f.offset, size_t(37)});
        memcpy(data, f.body.data() + f.offset, count);
        f.offset += count;
        return count;
    }

    static bool begin(void *context, uint32_t size, const char *basename)
    {
        auto &f = *static_cast<Fixture *>(context);
        f.declared = size;
        f.basename = basename;
        return true;
    }

    static bool write(void *context, const uint8_t *data, size_t size)
    {
        auto &f = *static_cast<Fixture *>(context);
        f.rom.insert(f.rom.end(), data, data + size);
        return true;
    }

    static int readHistory(void *context, uint32_t offset, uint8_t *data)
    {
        auto &f = *static_cast<Fixture *>(context);
        assert(offset % CF_INFL_STREAM_SEGMENT == 0 && offset < sizeof f.history);
        ++f.historyReads;
        if (f.failHistoryRead) return -1;
        memcpy(data, f.history + offset, CF_INFL_STREAM_SEGMENT);
        return 0;
    }

    static int writeHistory(void *context, uint32_t offset, const uint8_t *data)
    {
        auto &f = *static_cast<Fixture *>(context);
        assert(offset % CF_INFL_STREAM_SEGMENT == 0 && offset < sizeof f.history);
        memcpy(f.history + offset, data, CF_INFL_STREAM_SEGMENT);
        return 0;
    }

    AirDropArchiveResult decode()
    {
        return AirDropReadArchive({this, read, begin, write, readHistory, writeHistory}, 256 * 1024);
    }

    bool hasTrailer()
    {
        const auto framing = frame(body);
        if (!framing.atRecordEnd()) return false;
        offset = framing.lastRecordOffset();
        assert(offset > 0 && offset < body.size());
        return AirDropCheckArchiveTrailer({this, read, begin, write, readHistory, writeHistory}) == AirDropArchiveResult::Ok;
    }
};

int main()
{
    assert(!frame({0, 0, 0, 0}).hasTerminator());
    // Include overlapping copies and a repeated pattern spanning the 32 KiB ring.
    Bytes rom(196608);
    uint32_t prng = 3;
    for (size_t i = 0; i < 29000; ++i) {
        prng = prng * 1664525u + 1013904223u;
        rom[i] = prng >> 24;
    }
    for (size_t i = 29000; i < 150000; ++i) rom[i] = rom[i % 29000];

    Bytes archive;
    addEntry(archive, ".", 0040000, {});
    addEntry(archive, "./._GAME.GBC", 0100000, {0x00, 0x05, 0x16, 0x07});
    addEntry(archive, "./folder/GAME.GBC", 0100000, rom);
    Bytes valid = archive;
    addEntry(valid, "TRAILER!!!", 0, {});
    valid.resize(valid.size() + 13, 0);
    for (bool compressed : {false, true}) {
        Bytes body = encode(valid, compressed);
        Fixture decoded{body};
        assert(decoded.decode() == AirDropArchiveResult::Ok);
        assert(decoded.declared == rom.size() && decoded.rom == rom && decoded.basename == "GAME.GBC");
        assert((decoded.historyReads > 0) == compressed);
        Fixture trailer{body};
        assert(trailer.hasTrailer() && trailer.rom.empty());
        assert(!frame(body).hasTerminator());

        Bytes terminated = body;
        appendLength(terminated, 0);
        assert(frame(terminated).hasTerminator());
        Fixture withTerminator{terminated};
        assert(withTerminator.decode() == AirDropArchiveResult::Ok);
        Fixture terminatedTrailer{terminated};
        assert(terminatedTrailer.hasTrailer());
        terminated.push_back(0);
        assert(!frame(terminated).hasTerminator());
        Fixture trailing{terminated};
        assert(trailing.decode() == AirDropArchiveResult::Invalid);
        Fixture trailingAfterTerminator{terminated};
        assert(!trailingAfterTerminator.hasTrailer());

        const Bytes missingTrailer = encode(archive, compressed);
        Fixture incomplete{missingTrailer};
        assert(!incomplete.hasTrailer());
        Bytes invalidTrailer = valid;
        invalidTrailer[invalidTrailer.size() - 14] = 1;
        const Bytes invalidTrailerBody = encode(invalidTrailer, compressed);
        Fixture missingNameTerminator{invalidTrailerBody};
        assert(!missingNameTerminator.hasTrailer());

        if (compressed) {
            Fixture historyUnavailable{body};
            historyUnavailable.failHistoryRead = true;
            assert(historyUnavailable.decode() == AirDropArchiveResult::Invalid);
            body.back() ^= 1;
            Fixture corrupt{body};
            assert(corrupt.decode() == AirDropArchiveResult::Invalid);
            Fixture corruptTrailer{body};
            assert(!corruptTrailer.hasTrailer());
        }
        body.pop_back();
        Fixture truncated{body};
        assert(truncated.decode() == AirDropArchiveResult::Invalid);
        Fixture truncatedTrailer{body};
        assert(!truncatedTrailer.hasTrailer());
    }

    const Bytes repeated(128 * 1024, 0xD7);
    Bytes shortMatches;
    addEntry(shortMatches, "./repeat.gbc", 0100000, repeated);
    addEntry(shortMatches, "TRAILER!!!", 0, {});
    const Bytes shortMatchBody = encode(shortMatches, true);
    Fixture cachedHistory{shortMatchBody};
    cachedHistory.failHistoryRead = true;
    assert(cachedHistory.decode() == AirDropArchiveResult::Ok && cachedHistory.rom == repeated);
    assert(cachedHistory.historyReads == 0);

    Bytes duplicate = archive;
    addEntry(duplicate, "./second.gb", 0100000, rom);
    addEntry(duplicate, "TRAILER!!!", 0, {});
    Bytes wrongType;
    addEntry(wrongType, "file.txt", 0100000, rom);
    addEntry(wrongType, "TRAILER!!!", 0, {});
    for (const auto *bad : {&archive, &duplicate, &wrongType}) {
        const Bytes body = encode(*bad, true);
        Fixture fixture{body};
        assert(fixture.decode() == AirDropArchiveResult::Invalid);
    }
    puts("AirDrop archive checks passed");
}
