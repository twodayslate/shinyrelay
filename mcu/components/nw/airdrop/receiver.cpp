#include "receiver.h"
#include "archive.h"
#include "storage.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <optional>
#include <strings.h>

#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/ssl_cache.h"
#include "mbedtls/x509_crt.h"
#include "nvs.h"
#if CONFIG_MBEDTLS_DYNAMIC_BUFFER
#include "mbedtls/esp_mbedtls_dynamic.h"
#endif
#include "vendor/awdl/port/awdl_port_esp32.h"
#include "vendor/protocol/ad_bplist.h"

extern "C" {
#include "cf_esp.h"
#include "cf_inflate.h"
#include "cf_rc_dev.h"
#include "cf_sha256.h"
#include "cwl.h"
#include "cwl_online.h"
#include "cwl_priv.h"
#include "nw_dev.h"
#include "sd.h"

int CfDev_FpgaVersion(unsigned *major, unsigned *minor);
int CfDev_FpgaRecovery(void);
int CfDev_AirDropBusy(int cartridge);
int CfDev_AirDropCartSupported(void);
const char *CfDev_AirDropCartWrite(uint32_t size, uint32_t crc, const uint8_t sha[32],
                                  const char *title, void (*pct)(int));
}

void AirDropStartDiscovery(const AwdlIdentity &identity);
void AirDropPauseAnnouncements();
unsigned AirDropAnnouncements();
void AirDropStopDiscovery();

namespace {

constexpr uint16_t AirDropPort = 8770;
constexpr uint32_t MaxBody = CF_RC_ROM_MAX + 128 * 1024;
// The last 32 KiB of scratch remain available for the DEFLATE history.
constexpr uint32_t ArchiveCapacity = CF_RC_SCRATCH_SIZE - CF_INFL_STREAM_WINDOW;
constexpr uint32_t ScratchRow = 1024;
constexpr size_t IdentityCapacity = 320;
constexpr int64_t Second = 1000000;
constexpr size_t PendingConnections = 4;
constexpr int64_t HandshakeTimeout = 12 * Second;
constexpr int64_t AwdlHandshakeTimeout = 20 * Second;
constexpr int64_t RequestTimeout = 12 * Second;
constexpr int64_t ArchiveEndWait = 6 * Second;
constexpr int64_t UploadIdleTimeout = 2 * 60 * Second;
constexpr int64_t UploadTimeout = 30 * 60 * Second;
constexpr int64_t UploadCloseTimeout = 8 * Second;
constexpr int64_t HandshakeIdle = 1200 * 1000;
std::atomic<AirDropState> state{AirDropIdle};
std::atomic<AirDropDestination> destination{AirDropAuto};
std::atomic<AirDropSaveResult> saveResult{AirDropSaveResult::None};
std::atomic<const char *> receiveError{nullptr};
std::atomic<const char *> saveError{nullptr};
std::atomic<uint32_t> receivedBytes{0};
std::atomic<uint32_t> expectedBytes{0};
std::atomic<int> cartridgeProgress{0};
char cartridgeTitle[17];
std::atomic_bool localMode{false};
char localAddress[INET_ADDRSTRLEN];
char localCode[21];
std::atomic_bool stop;
bool radioNeedsCleanup; // Only accessed by the receive worker.

constexpr char TransferNamespace[] = "airdrop";
constexpr char TransferKey[] = "receiving";

bool recordTransfer(bool receiving)
{
    nvs_handle_t handle;
    esp_err_t error = nvs_open(TransferNamespace, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = receiving ? nvs_set_u8(handle, TransferKey, 1) : nvs_erase_key(handle, TransferKey);
        if (error == ESP_OK) error = nvs_commit(handle);
        if (!receiving && error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
        nvs_close(handle);
    }
    if (error != ESP_OK) printf("airdrop: cannot record transfer state (%s)\n", esp_err_to_name(error));
    return error == ESP_OK;
}

void recoverTransfer()
{
    nvs_handle_t handle;
    if (nvs_open(TransferNamespace, NVS_READONLY, &handle) != ESP_OK) return;
    uint8_t pending = 0;
    const esp_err_t error = nvs_get_u8(handle, TransferKey, &pending);
    nvs_close(handle);
    if (error == ESP_OK && pending) {
        receiveError = "TRANSFER INTERRUPTED";
        state = AirDropFailed;
        puts("airdrop: previous transfer interrupted by restart");
        recordTransfer(false);
    }
}

bool activeState(AirDropState current)
{
    return (current >= AirDropStarting && current <= AirDropSaving) || current == AirDropApproved ||
           current == AirDropConfirmCartridge || current == AirDropWritingCartridge || current == AirDropUnpackingCartridge;
}

bool toCartridge() { return destination.load() == AirDropCartridge; }

void hexBytes(char *text, const uint8_t *bytes, size_t size)
{
    static constexpr char Digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < size; ++i) {
        text[2 * i] = Digits[bytes[i] >> 4];
        text[2 * i + 1] = Digits[bytes[i] & 15];
    }
    text[2 * size] = 0;
}

bool verifyStagedCartridge(const AirDropGame &game);

int radioEntropy(void *, unsigned char *buffer, size_t size)
{
    esp_fill_random(buffer, size);
    return 0;
}

struct TlsServer {
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    mbedtls_ssl_config config;
    mbedtls_ssl_cache_context cache;
    mbedtls_ctr_drbg_context rng;

    TlsServer()
    {
        mbedtls_x509_crt_init(&cert);
        mbedtls_pk_init(&key);
        mbedtls_ssl_config_init(&config);
        mbedtls_ssl_cache_init(&cache);
        mbedtls_ctr_drbg_init(&rng);
    }

    ~TlsServer()
    {
        mbedtls_ssl_cache_free(&cache);
        mbedtls_ssl_config_free(&config);
        mbedtls_pk_free(&key);
        mbedtls_x509_crt_free(&cert);
        mbedtls_ctr_drbg_free(&rng);
    }

    int init()
    {
        static constexpr unsigned char Personalization[] = "Chromatic AirDrop TLS";
        int error = mbedtls_ctr_drbg_seed(&rng, radioEntropy, nullptr, Personalization,
                                           sizeof Personalization - 1);
        if (error) return error;
        error = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
        if (error) return error;
        error = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), mbedtls_ctr_drbg_random, &rng);
        if (error) return error;

        mbedtls_x509write_cert writer;
        mbedtls_x509write_crt_init(&writer);
        mbedtls_x509write_crt_set_version(&writer, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&writer, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&writer, &key);
        mbedtls_x509write_crt_set_issuer_key(&writer, &key);
        unsigned char serial[16];
        esp_fill_random(serial, sizeof serial);
        serial[0] = (serial[0] & 0x7f) | 1;
        uint8_t der[512];
        error = mbedtls_x509write_crt_set_serial_raw(&writer, serial, sizeof serial);
        if (!error) error = mbedtls_x509write_crt_set_subject_name(&writer, "CN=Chromatic");
        if (!error) error = mbedtls_x509write_crt_set_issuer_name(&writer, "CN=Chromatic");
        if (!error) error = mbedtls_x509write_crt_set_validity(&writer, "20250101000000", "20491231235959");
        // The mbedTLS v3 writer emits an invalid empty extensions sequence when
        // no extension is set. Advertise this key for server signatures only.
        if (!error) error = mbedtls_x509write_crt_set_basic_constraints(&writer, 0, -1);
        if (!error) error = mbedtls_x509write_crt_set_key_usage(&writer, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
        if (!error) error = mbedtls_x509write_crt_der(&writer, der, sizeof der, mbedtls_ctr_drbg_random, &rng);
        mbedtls_x509write_crt_free(&writer);
        if (error <= 0) return error ? error : -1;
        error = mbedtls_x509_crt_parse_der(&cert, der + sizeof der - error, error);
        if (error) return error;
        error = mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_SERVER,
                                           MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
        if (error) return error;
        mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &rng);
        mbedtls_ssl_conf_authmode(&config, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_min_tls_version(&config, MBEDTLS_SSL_VERSION_TLS1_2);
        static const char *protocols[] = {"http/1.1", nullptr};
        error = mbedtls_ssl_conf_alpn_protocols(&config, protocols);
        if (error) return error;
        mbedtls_ssl_cache_set_max_entries(&cache, 2);
        mbedtls_ssl_conf_session_cache(&config, &cache, mbedtls_ssl_cache_get, mbedtls_ssl_cache_set);
        return mbedtls_ssl_conf_own_cert(&config, &cert, &key);
    }
};

struct Connection {
    int fd;
    mbedtls_net_context net;
    mbedtls_ssl_context ssl;
    int64_t deadline;
    int64_t uploadEnd = 0;
    int64_t handshakeWork = 0;
    int readError = 0;
    uint8_t buffer[1024];
    size_t pending = 0;
    size_t offset = 0;
    bool uploadBufferReserved = false;

    explicit Connection(int socket, int64_t until) : fd(socket), net{socket}, deadline(until)
    {
        mbedtls_ssl_init(&ssl);
    }

    ~Connection()
    {
        mbedtls_ssl_free(&ssl);
        close(fd);
    }

    bool active() const { return !stop && esp_timer_get_time() < deadline; }

    bool reserveUploadBuffer()
    {
#if CONFIG_MBEDTLS_DYNAMIC_BUFFER
        if (uploadBufferReserved || offset != pending || mbedtls_ssl_check_pending(&ssl) ||
            !ssl.MBEDTLS_PRIVATE(in_buf)) return true;
        // Keep the receive record buffer for the life of this connection.
        // Reallocating it between records competes with the network packet pool.
        if (esp_mbedtls_dynamic_set_rx_buf_static(&ssl) != ESP_OK) return false;
        uploadBufferReserved = true;
#endif
        return true;
    }

    void beginUpload()
    {
        const int64_t now = esp_timer_get_time();
        uploadEnd = now + UploadTimeout;
        deadline = now + UploadIdleTimeout;
    }

    void noteUploadProgress()
    {
        if (uploadEnd) deadline = std::min(uploadEnd, esp_timer_get_time() + UploadIdleTimeout);
    }

    int flushHandshake()
    {
        while (offset < pending) {
            const int count = mbedtls_net_send(&net, buffer + offset, pending - offset);
            if (count <= 0) return count ? count : MBEDTLS_ERR_NET_CONN_RESET;
            offset += count;
        }
        offset = pending = 0;
        return 0;
    }

    static int queueHandshake(void *context, const unsigned char *data, size_t size)
    {
        auto &conn = *static_cast<Connection *>(context);
        if (size > sizeof conn.buffer - conn.pending) {
            const int error = conn.flushHandshake();
            if (error) return error;
            if (size > sizeof conn.buffer) return mbedtls_net_send(&conn.net, data, size);
        }
        memcpy(conn.buffer + conn.pending, data, size);
        conn.pending += size;
        return size;
    }

    static int sendNetwork(void *context, const unsigned char *data, size_t size)
    {
        auto &conn = *static_cast<Connection *>(context);
        return mbedtls_net_send(&conn.net, data, size);
    }

    static int receiveNetwork(void *context, unsigned char *data, size_t size)
    {
        auto &conn = *static_cast<Connection *>(context);
        const int count = mbedtls_net_recv(&conn.net, data, size);
        // A record can arrive across several channel windows. Count the
        // TCP bytes while TLS is still assembling it.
        if (count > 0) conn.noteUploadProgress();
        return count;
    }

    int handshake()
    {
        int error = flushHandshake();
        if (error) return error;
        const int64_t start = esp_timer_get_time();
        const int result = mbedtls_ssl_handshake(&ssl);
        handshakeWork += esp_timer_get_time() - start;
        error = flushHandshake();
        if (error) return error;
        if (!result) mbedtls_ssl_set_bio(&ssl, this, sendNetwork, receiveNetwork, nullptr);
        return result;
    }

    int start(TlsServer &server)
    {
        const int error = mbedtls_ssl_setup(&ssl, &server.config);
        if (error) return error;
        // Send each handshake flight together. AWDL can take a full channel
        // cycle to deliver individual TCP segments that miss the same window.
        mbedtls_ssl_set_bio(&ssl, this, queueHandshake, receiveNetwork, nullptr);
        return handshake();
    }

    bool waitForIo(int result)
    {
        if (result != MBEDTLS_ERR_SSL_WANT_READ && result != MBEDTLS_ERR_SSL_WANT_WRITE) return true;
        fd_set sockets;
        FD_ZERO(&sockets);
        FD_SET(fd, &sockets);
        const bool read = result == MBEDTLS_ERR_SSL_WANT_READ;
        timeval timeout{0, 200000};
        return select(fd + 1, read ? &sockets : nullptr, read ? nullptr : &sockets,
                      nullptr, &timeout) >= 0 && active();
    }

    int readRecord()
    {
        const int count = mbedtls_ssl_read(&ssl, buffer, sizeof buffer);
        if (count > 0) {
            pending = count;
            offset = 0;
        } else if (count != MBEDTLS_ERR_SSL_WANT_READ && count != MBEDTLS_ERR_SSL_WANT_WRITE) {
            readError = count ? count : MBEDTLS_ERR_NET_CONN_RESET;
            if (count != 0 && count != MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
                printf("airdrop: TLS read failed (%d), largest heap block %zu\n", count,
                       heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        }
        return count;
    }

    int waitForPlaintext(int64_t until)
    {
        while (active()) {
            if (offset < pending) return 1;
            if (esp_timer_get_time() >= until) return 0;
            const int count = readRecord();
            if (count > 0) return 1;
            if (count != MBEDTLS_ERR_SSL_WANT_READ && count != MBEDTLS_ERR_SSL_WANT_WRITE)
                return -1;
            if (!waitForIo(count)) return -1;
        }
        return -1;
    }

    int read(uint8_t *dst, size_t size)
    {
        if (waitForPlaintext(INT64_MAX) != 1) return -1;
        const size_t take = std::min(size, pending - offset);
        memcpy(dst, buffer + offset, take);
        offset += take;
        return take;
    }

    bool line(char *dst, size_t size)
    {
        uint8_t byte;
        for (size_t i = 0; i + 1 < size; ++i) {
            if (read(&byte, 1) != 1 || byte == 0 || byte == '\n') return false;
            if (byte == '\r') {
                dst[i] = 0;
                return read(&byte, 1) == 1 && byte == '\n';
            }
            dst[i] = byte;
        }
        return false;
    }

    bool write(const void *data, size_t size)
    {
        auto *bytes = static_cast<const uint8_t *>(data);
        while (size) {
            if (!active()) return false;
            const int count = mbedtls_ssl_write(&ssl, bytes, size);
            if (count == MBEDTLS_ERR_SSL_WANT_WRITE || count == MBEDTLS_ERR_SSL_WANT_READ) {
                if (!waitForIo(count)) return false;
                continue;
            }
            if (count <= 0) return false;
            size -= count;
            bytes += count;
        }
        return true;
    }

    bool response(const char *status, const void *body = nullptr, size_t size = 0, bool keepAlive = false)
    {
        constexpr size_t HeaderCapacity = 160;
        char message[HeaderCapacity + IdentityCapacity];
        const int length = snprintf(message, HeaderCapacity,
            "HTTP/1.1 %s\r\nContent-Type: application/octet-stream\r\n"
            "Content-Length: %u\r\nConnection: %s\r\n\r\n", status, unsigned(size),
            keepAlive ? "keep-alive" : "close");
        if (length < 0 || size_t(length) >= HeaderCapacity || size > IdentityCapacity) return false;
        if (size) memcpy(message + length, body, size);
        return write(message, length + size);
    }

    bool finishUpload(const char *status, const void *body = nullptr, size_t size = 0)
    {
        // Reply even if the upload's receive deadline expired. Keep the radio
        // up while the sender drains the reply and closes its side of TCP.
        uploadEnd = 0;
        deadline = esp_timer_get_time() + UploadCloseTimeout;
        if (!response(status, body, size)) {
            printf("airdrop: could not send upload response %s\n", status);
            return false;
        }
        while (active()) {
            const int result = mbedtls_ssl_close_notify(&ssl);
            if (!result) {
                shutdown(fd, SHUT_WR);
                uint8_t discard[128];
                while (active() && read(discard, sizeof discard) > 0) {}
                break;
            }
            if (result != MBEDTLS_ERR_SSL_WANT_WRITE && result != MBEDTLS_ERR_SSL_WANT_READ) break;
            if (!waitForIo(result)) break;
        }
        return true;
    }
};

bool number(const char *text, unsigned base, uint32_t &out)
{
    if (!*text) return false;
    out = 0;
    for (; *text; ++text) {
        unsigned digit;
        if (*text >= '0' && *text <= '9') digit = *text - '0';
        else if (*text >= 'a' && *text <= 'f') digit = *text - 'a' + 10;
        else if (*text >= 'A' && *text <= 'F') digit = *text - 'A' + 10;
        else return false;
        if (digit >= base || out > (MaxBody - digit) / base) return false;
        out = out * base + digit;
    }
    return true;
}

struct Request {
    char route[16] = {};
    bool chunked = false;
    bool hasLength = false;
    bool expect = false;
    bool close = false;
    uint32_t length = 0;
    char file[64] = {};

    bool parse(Connection &connection)
    {
        char line[1024];
        if (!connection.line(line, sizeof line) || strncmp(line, "POST ", 5)) return false;
        char *space = strchr(line + 5, ' ');
        if (!space || space - (line + 5) >= sizeof route || strcmp(space, " HTTP/1.1")) return false;
        memcpy(route, line + 5, space - (line + 5));
        for (unsigned i = 0; i < 32; ++i) {
            if (!connection.line(line, sizeof line)) return false;
            if (!*line) return !(chunked && hasLength);
            char *value = strchr(line, ':');
            if (!value) return false;
            *value++ = 0;
            while (*value == ' ' || *value == '\t') ++value;
            if (!strcasecmp(line, "Content-Length")) {
                if (hasLength || !number(value, 10, length)) return false;
                hasLength = true;
            } else if (!strcasecmp(line, "Transfer-Encoding")) {
                if (chunked || strcasecmp(value, "chunked")) return false;
                chunked = true;
            } else if (!strcasecmp(line, "X-Chromatic-File")) {
                if (*file || strlen(value) >= sizeof file || strpbrk(value, "/\\")) return false;
                strcpy(file, value);
            } else if (!strcasecmp(line, "Expect")) {
                if (strcasecmp(value, "100-continue")) return false;
                expect = true;
            } else if (!strcasecmp(line, "Connection")) {
                while (*value) {
                    value += strspn(value, ", \t");
                    const size_t length = strcspn(value, ",");
                    size_t tokenLength = length;
                    while (tokenLength && (value[tokenLength - 1] == ' ' || value[tokenLength - 1] == '\t'))
                        --tokenLength;
                    if (tokenLength == 5 && !strncasecmp(value, "close", tokenLength)) close = true;
                    value += length;
                }
            }
        }
        return false;
    }
};

struct Body {
    static constexpr int BetweenChunks = -2;
    Connection &conn;
    bool chunked;
    uint32_t remaining;
    uint32_t consumed = 0;
    bool boundary = false;
    bool end = false;
    const char *readStage = "data";

    int read(uint8_t *dst, size_t size, bool checkForArchiveEnd = false)
    {
        if (end) return 0;
        if (!remaining) {
            if (!chunked) return 0;
            char line[128];
            const int64_t nextChunk = checkForArchiveEnd ? esp_timer_get_time() + ArchiveEndWait : INT64_MAX;
            readStage = "chunk delimiter";
            if (boundary) {
                const int available = conn.waitForPlaintext(nextChunk);
                if (!available) return BetweenChunks;
                if (available < 0 || !conn.line(line, sizeof line) || *line) return -1;
                boundary = false;
            }
            readStage = "chunk size";
            const int available = conn.waitForPlaintext(nextChunk);
            if (!available) return BetweenChunks;
            if (available < 0) return -1;
            if (!conn.line(line, sizeof line)) return -1;
            if (char *extension = strchr(line, ';')) *extension = 0;
            if (!number(line, 16, remaining) || remaining > MaxBody - consumed) return -1;
            if (!remaining) {
                readStage = "trailers";
                for (unsigned i = 0; i < 16; ++i) {
                    if (!conn.line(line, sizeof line)) return -1;
                    if (!*line) { end = true; return 0; }
                }
                return -1;
            }
            boundary = true;
        }
        readStage = "data";
        const int count = conn.read(dst, std::min<size_t>(remaining, size));
        if (count < 0) return -1;
        remaining -= count;
        consumed += count;
        return count;
    }

    bool drain()
    {
        uint8_t discard[256];
        int count;
        do { count = read(discard, sizeof discard); } while (count > 0);
        return count == 0;
    }
};

struct ArchiveCheckHistory {
    static constexpr size_t Rows = 4;
    static constexpr uint32_t Caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    static constexpr uint32_t HeapReserve = 3 * 1024;
    struct Row {
        uint8_t *data = nullptr;
        uint32_t offset = UINT32_MAX;
    };
    std::array<Row, Rows> rows{};
    size_t count = 0;
    bool reserved = false;

    ~ArchiveCheckHistory()
    {
        for (const auto &row : rows) heap_caps_free(row.data);
    }

    int read(uint32_t offset, uint8_t *data)
    {
        if (!reserved) {
            reserved = true;
            // The inflater and the scratch read buffer are already allocated.
            for (auto &row : rows) {
                if (heap_caps_get_free_size(Caps) < HeapReserve + CF_INFL_STREAM_SEGMENT) break;
                row.data = static_cast<uint8_t *>(heap_caps_malloc(CF_INFL_STREAM_SEGMENT, Caps));
                if (!row.data) break;
                ++count;
            }
        }
        const auto end = rows.begin() + count;
        auto match = std::find_if(rows.begin(), end, [offset](const Row &row) { return row.offset == offset; });
        if (match == end) {
            const uint32_t scratch = ArchiveCapacity + offset;
            // A history lookup is a single row, with no read-ahead.
            const int error = CfRc_ScratchReadFast(scratch, data, CF_INFL_STREAM_SEGMENT, scratch + CF_INFL_STREAM_SEGMENT);
            if (!count || error) return error;
            match = end - 1;
            match->offset = offset;
            memcpy(match->data, data, CF_INFL_STREAM_SEGMENT);
        } else {
            memcpy(data, match->data, CF_INFL_STREAM_SEGMENT);
        }
        std::rotate(rows.begin(), match, match + 1);
        return 0;
    }

    int write(uint32_t offset, const uint8_t *data)
    {
        const int error = CfRc_ScratchWriteKib(ArchiveCapacity + offset, data);
        if (error) return error;
        for (auto &row : rows) {
            if (row.offset == offset) memcpy(row.data, data, CF_INFL_STREAM_SEGMENT);
        }
        return 0;
    }
};

struct CartridgeArchive {
    uint8_t *row = nullptr;
    uint32_t size = 0;
    uint32_t checksum = 0;
    uint32_t position = 0;
    uint32_t readChecksum = 0;
    bool ready = false;
    uint32_t bufferedRow = UINT32_MAX;

    bool reserve()
    {
        if (!row) row = static_cast<uint8_t *>(heap_caps_malloc(ScratchRow, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        return row != nullptr;
    }

    void release()
    {
        if (row) heap_caps_free(row);
        row = nullptr;
    }

    // Return 1 for a complete upload, 0 if the decoder must read the
    // remaining bytes from the socket, and -1 for an interrupted upload.
    int receive(Body &body)
    {
        uint32_t checkedAt = 0;
        AirDropArchiveFraming framing;
        while (size < ArchiveCapacity) {
            uint32_t used = 0;
            while (used < ScratchRow) {
                const int count = body.read(row + used, ScratchRow - used, body.consumed != checkedAt);
                if (count == Body::BetweenChunks) {
                    checkedAt = body.consumed;
                    if (!framing.atRecordEnd()) continue;
                    const int complete = checkArchiveEnd(used, framing.lastRecordOffset());
                    if (complete) return complete;
                    continue;
                }
                if (count < 0) return -1;
                if (!count) break;
                framing.append(row + used, count);
                used += count;
                receivedBytes = body.consumed;
            }
            if (used) {
                checksum = cf_crc32(checksum, row, used);
                memset(row + used, 0, ScratchRow - used);
                if (CfRc_ScratchWriteKib(size, row)) return -1;
                size += used;
            }
            if (used < ScratchRow) return size ? 1 : -1;
        }
        return !body.chunked && !body.remaining ? 1 : 0;
    }

    int checkArchiveEnd(uint32_t used, uint32_t lastRecord)
    {
        // Finder can leave the final HTTP chunk pending. A complete CPIO
        // trailer lets us acknowledge receipt before unpacking the ROM.
        const uint32_t candidateChecksum = used ? cf_crc32(checksum, row, used) : checksum;
        if (used) {
            memset(row + used, 0, ScratchRow - used);
            if (CfRc_ScratchWriteKib(size, row)) return -1;
        }
        CartridgeArchive candidate{row, size + used, candidateChecksum};
        const int64_t started = esp_timer_get_time();
        printf("airdrop: checking archive end at %lu bytes\n", static_cast<unsigned long>(candidate.size));
        struct {
            CartridgeArchive &archive;
            ArchiveCheckHistory history;
            bool tailOnly = false;
        } check{candidate, {}};
        using Check = decltype(check);
        const AirDropArchiveIO probe{
            &check,
            [](void *context, uint8_t *data, size_t len) {
                auto &check = *static_cast<Check *>(context);
                return stop ? -1 : check.archive.read(data, len, !check.tailOnly, !check.tailOnly);
            },
            [](void *, uint32_t, const char *) { return true; },
            [](void *, const uint8_t *, size_t) { return !stop; },
            [](void *context, uint32_t offset, uint8_t *data) {
                return static_cast<Check *>(context)->history.read(offset, data);
            },
            [](void *context, uint32_t offset, const uint8_t *data) {
                return static_cast<Check *>(context)->history.write(offset, data);
            },
        };
        bool trailer = false;
        if (lastRecord) {
            candidate.position = lastRecord;
            check.tailOnly = true;
            trailer = AirDropArchiveEndsInTrailer(probe);
            candidate.position = 0;
            check.tailOnly = false;
        }
        const auto result = trailer ? AirDropArchiveResult::Ok : AirDropReadArchive(probe, CF_RC_ROM_MAX);
        if (result == AirDropArchiveResult::Ok) {
            size = candidate.size;
            checksum = candidateChecksum;
            printf("airdrop: verified archive %s without final HTTP chunk in %lu ms\n", trailer ? "trailer" : "end",
                   static_cast<unsigned long>((esp_timer_get_time() - started) / 1000));
            return 1;
        }
        printf("airdrop: archive end check at %lu bytes needs more data or failed (%d)\n",
               static_cast<unsigned long>(candidate.size), int(result));
        if (used && CfRc_PsramRead(CF_RC_SCRATCH_BASE + size, row, used)) return -1;
        return 0;
    }

    int read(uint8_t *dst, size_t len, bool fast = false, bool verifyWhole = true)
    {
        if (position == size) return 0;
        const uint32_t inRow = position % ScratchRow;
        const uint32_t start = position - inRow;
        if (start != bufferedRow) {
            const uint32_t count = std::min(ScratchRow, size - start);
            // The archive CRC detects stale reads. Keep read-ahead off because
            // the decoder interleaves archive reads and history window I/O.
            const int error = fast ? CfRc_ScratchReadFast(start, row, count, start + count)
                                   : CfRc_PsramRead(CF_RC_SCRATCH_BASE + start, row, count);
            if (error) return -1;
            bufferedRow = start;
        }
        const size_t count = std::min({len, size_t(ScratchRow - inRow), size_t(size - position)});
        memcpy(dst, row + inRow, count);
        if (verifyWhole) readChecksum = cf_crc32(readChecksum, dst, count);
        position += count;
        return verifyWhole && position == size && readChecksum != checksum ? -1 : int(count);
    }
};

struct UnpackHistory {
    static constexpr uint32_t PageSize = 4 * 1024;
    static constexpr uint32_t HeapReserve = 20 * 1024;
    static constexpr uint32_t Caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    static_assert(PageSize % CF_INFL_STREAM_SEGMENT == 0);
    static_assert(CF_INFL_STREAM_WINDOW % PageSize == 0);
    std::array<uint8_t *, CF_INFL_STREAM_WINDOW / PageSize> pages{};

    ~UnpackHistory()
    {
        for (auto *page : pages) heap_caps_free(page);
    }

    void reserve()
    {
        unsigned cached = 0;
        for (auto &page : pages) {
            if (heap_caps_get_free_size(Caps) < HeapReserve + PageSize) break;
            page = static_cast<uint8_t *>(heap_caps_malloc(PageSize, Caps));
            if (!page) break;
            cached += PageSize;
        }
        printf("airdrop: cached %u/%u KiB of unpacking history\n", cached / 1024, CF_INFL_STREAM_WINDOW / 1024);
    }

    uint8_t *segment(uint32_t offset) const
    {
        auto *page = pages[offset / PageSize];
        return page ? page + offset % PageSize : nullptr;
    }
};

struct Transfer {
    Body *body;
    CartridgeArchive *archive = nullptr;
    AirDropGame game;
    UnpackHistory *history = nullptr;
    uint32_t written = 0;
    bool ramHeld = false;
    cf_sha256_t hash{};
    uint8_t header[0x150] = {};

    ~Transfer()
    {
        if (!ramHeld) return;
        if (toCartridge()) CfRc_AirDropRamDiscard();
        else CfRc_RamRelease();
    }

    bool active() const { return !stop && (!body || body->conn.active()); }

    static int read(void *context, uint8_t *dst, size_t size)
    {
        auto &self = *static_cast<Transfer *>(context);
        if (!self.active()) return -1;
        if (self.archive && self.archive->position < self.archive->size) {
            const int count = self.archive->read(dst, size);
            if (count > 0 && self.body) self.body->conn.noteUploadProgress();
            return count;
        }
        return self.body ? self.body->read(dst, size) : 0;
    }

    static bool begin(void *context, uint32_t size, const char *basename)
    {
        auto &self = *static_cast<Transfer *>(context);
        auto &game = self.game;
        if (toCartridge()) cf_sha256_init(&self.hash);
        game.size = size;
        receivedBytes = 0;
        expectedBytes = size;
        const char *extension = !strcasecmp(strrchr(basename, '.'), ".gbc") ? ".gbc" : ".gb";
        if (sdc_clean_file(basename, extension, game.file, sizeof game.file))
            snprintf(game.file, sizeof game.file, "game%s", extension);
        return true;
    }

    static bool write(void *context, const uint8_t *data, size_t size)
    {
        auto &self = *static_cast<Transfer *>(context);
        if (!self.active()) return false;
        if (toCartridge()) cf_sha256_update(&self.hash, data, size);
        if (self.written < sizeof self.header) {
            const size_t take = std::min<size_t>(size, sizeof self.header - self.written);
            memcpy(self.header + self.written, data, take);
            self.written += take;
            if (self.written < sizeof self.header) return true;
            const uint8_t *cart = self.header + 0x100;
            sdc_hdr_t info;
            if (!cf_header_ok(cart) || sdc_hdr_parse(self.header, self.game.size, &info) ||
                CfDev_AirDropBusy(toCartridge())) return false;
            cf_title_from_header(cart, self.game.title);
            self.game.saveSize = cf_lib_cart_save(info.type, info.ramsz);
            self.game.fitsCartridge = info.mbc == 5 && info.ramsz <= 3 &&
                                      info.rom_banks * 0x4000u == self.game.size;
            if (CfRc_RamPut(0, self.header, sizeof self.header)) return false;
            self.game.crc = cf_crc32(0, self.header, sizeof self.header);
            data += take;
            size -= take;
        }
        if (size && CfRc_RamPut(self.written, data, size)) return false;
        self.game.crc = cf_crc32(self.game.crc, data, size);
        self.written += size;
        receivedBytes = self.written;
        return true;
    }

    static int readHistory(void *context, uint32_t offset, uint8_t *data)
    {
        const auto &self = *static_cast<Transfer *>(context);
        if (!self.active()) return -1;
        if (auto *segment = self.history ? self.history->segment(offset) : nullptr) {
            memcpy(data, segment, CF_INFL_STREAM_SEGMENT);
            return 0;
        }
        return toCartridge() ? CfRc_PsramRead(CF_RC_SCRATCH_BASE + ArchiveCapacity + offset, data, CF_INFL_STREAM_SEGMENT)
                             : CfRc_ScratchRead(offset, data, CF_INFL_STREAM_SEGMENT);
    }

    static int writeHistory(void *context, uint32_t offset, const uint8_t *data)
    {
        auto &self = *static_cast<Transfer *>(context);
        if (!self.active()) return -1;
        if (auto *segment = self.history ? self.history->segment(offset) : nullptr) {
            memcpy(segment, data, CF_INFL_STREAM_SEGMENT);
            return 0;
        }
        return CfRc_ScratchWriteKib(offset + (toCartridge() ? ArchiveCapacity : 0), data);
    }

    AirDropArchiveResult decode()
    {
        const AirDropArchiveIO io{this, read, begin, write, readHistory, writeHistory};
        return AirDropReadArchive(io, CF_RC_ROM_MAX);
    }

    bool finish()
    {
        if (toCartridge()) cf_sha256_final(&hash, game.sha);
        return ramHeld && written == game.size && CfRc_RamEnd(game.size) == 0;
    }
};

struct Receiver {
    TlsServer server;
    AirDropGame &game;
    CartridgeArchive &cartArchive;
    sockaddr_in6 permitted{};
    int64_t permissionUntil = 0;
    bool ramHeld = false;
    bool verified = false;
    bool recorded = false;

    Receiver(AirDropGame &game, CartridgeArchive &cartArchive) : game(game), cartArchive(cartArchive) {}

    ~Receiver()
    {
        if (ramHeld) CfRc_RamRelease();
    }

    bool fromApprovedPeer(const sockaddr_in6 &peer) const
    {
        return esp_timer_get_time() < permissionUntil && peer.sin6_scope_id == permitted.sin6_scope_id &&
               !memcmp(&peer.sin6_addr, &permitted.sin6_addr, sizeof peer.sin6_addr);
    }

    bool identity(Connection &conn, bool discover, bool keepAlive = false)
    {
        const char capabilities[] = "{\"Version\":1}";
        const AdBplistKV fields[] = {
            {"ReceiverComputerName", AD_BP_STR, "Chromatic", 0, 0},
            {"ReceiverModelName", AD_BP_STR, "M5Stack", 0, 0},
            {"ReceiverMediaCapabilities", AD_BP_DATA, capabilities, sizeof capabilities - 1, 0},
        };
        uint8_t reply[IdentityCapacity];
        const size_t size = ad_bplist_dict(reply, sizeof reply, fields, discover ? 3 : 2);
        return size && conn.response("200 OK", reply, size, keepAlive);
    }

    bool stageLocal(Body &body, const Request &req)
    {
        Transfer transfer{&body, nullptr, {}};
        transfer.ramHeld = true;
        ramHeld = false;
        if (toCartridge() && CfRc_AirDropRamBegin(1)) {
            receiveError = "COULD NOT START STAGING";
            return body.conn.finishUpload("503 Service Unavailable");
        }
        Transfer::begin(&transfer, req.length, req.file);
        uint8_t block[1024];
        int count;
        do {
            count = body.read(block, sizeof block);
        } while (count > 0 && Transfer::write(&transfer, block, count));
        if (count || !transfer.finish()) {
            if (stop) return false;
            receiveError = "COULD NOT STAGE ROM";
            return body.conn.finishUpload("422 Unprocessable Content");
        }

        state = AirDropSaving;
        char sha[65];
        if (toCartridge()) {
            if (!transfer.game.fitsCartridge) {
                receiveError = "ROM DOES NOT MATCH DEVDAY MBC5";
                return body.conn.finishUpload("422 Unprocessable Content");
            }
            if (!verifyStagedCartridge(transfer.game)) {
                receiveError = "STAGED ROM CHECK FAILED";
                return body.conn.finishUpload("422 Unprocessable Content");
            }
            verified = true;
            hexBytes(sha, transfer.game.sha, sizeof transfer.game.sha);
            printf("airdrop: verified %lu staged ROM bytes, SHA-256 %s\n",
                   static_cast<unsigned long>(transfer.game.size), sha);
        }
        if (!body.conn.finishUpload("200 OK", toCartridge() ? sha : nullptr, toCartridge() ? 64 : 0)) {
            receiveError = "SENDER CONNECTION LOST";
            return false;
        }
        game = transfer.game;
        transfer.ramHeld = false;
        return true;
    }

    // A successful Ask can leave this TLS connection open for Upload.
    bool handle(Connection &conn, const sockaddr_in6 &peer, int64_t until, int &listener)
    {
        conn.deadline = std::min(until, esp_timer_get_time() + RequestTimeout);
        if (fromApprovedPeer(peer) && !conn.reserveUploadBuffer()) {
            receiveError = "RECEIVER OUT OF MEMORY";
            conn.response("503 Service Unavailable");
            return false;
        }
        Request req;
        if (!req.parse(conn)) return false;
        const bool local = localMode.load();
        if (local && !strcmp(req.route, "/Upload")) {
            const char *extension = strrchr(req.file, '.');
            if (!extension || (strcasecmp(extension, ".gb") && strcasecmp(extension, ".gbc")) ||
                !req.hasLength || req.length < 0x150 || req.length > CF_RC_ROM_MAX) {
                conn.response("400 Bad Request");
                return false;
            }
        }
        if (req.expect) {
            constexpr char Continue[] = "HTTP/1.1 100 Continue\r\n\r\n";
            if (!conn.write(Continue, sizeof Continue - 1)) return false;
        }
        Body body{conn, req.chunked, req.length};
        if (!strcmp(req.route, "/Discover")) {
            if (identity(conn, true)) puts("airdrop: discovery reply sent");
            conn.deadline = std::min(conn.deadline, esp_timer_get_time() + Second);
            body.drain();
        } else if (!strcmp(req.route, "/Ask")) {
            if (esp_timer_get_time() < permissionUntil) {
                conn.response("409 Conflict");
                return false;
            }
            if (!local) AirDropPauseAnnouncements();
            state = AirDropPending;
            char address[INET6_ADDRSTRLEN];
            inet_ntop(AF_INET6, &peer.sin6_addr, address, sizeof address);
            printf("airdrop: request from %s. Use airdrop accept to receive it.\n", address);
            conn.deadline = std::min(until, esp_timer_get_time() + 25 * Second);
            // Read while the prompt is up instead of leaving metadata queued in TCP.
            if (!body.drain()) {
                if (stop) return false;
                if (conn.readError == MBEDTLS_ERR_SSL_ALLOC_FAILED) receiveError = "RECEIVER OUT OF MEMORY";
                else if (!conn.active()) receiveError = "APPROVAL DATA TIMED OUT";
                else receiveError = "SENDER CONNECTION LOST";
                printf("airdrop: approval metadata incomplete after %lu bytes (TLS %d)\n",
                       static_cast<unsigned long>(body.consumed), conn.readError);
                return false;
            }
            printf("airdrop: approval metadata received (%lu bytes)\n", static_cast<unsigned long>(body.consumed));
            while (state == AirDropPending && conn.active()) vTaskDelay(pdMS_TO_TICKS(25));
            if (state != AirDropApproved || !conn.active()) {
                receiveError = "APPROVAL TIMED OUT";
                conn.deadline = esp_timer_get_time() + Second;
                conn.response("403 Forbidden");
                return false;
            }
            conn.deadline = esp_timer_get_time() + HandshakeTimeout;
            if (!req.close && !conn.reserveUploadBuffer()) {
                receiveError = "RECEIVER OUT OF MEMORY";
                conn.response("503 Service Unavailable");
                return false;
            }
            if (CfDev_AirDropBusy(toCartridge()) || CfRc_Playing()) {
                receiveError = "GAME STORAGE BUSY";
                conn.response("503 Service Unavailable");
                return false;
            }
            // The cartridge path only needs one DMA row while receiving.
            // It leaves the existing game core running for the menu.
            ramHeld = !toCartridge();
            const int staging = ramHeld ? CfRc_AirDropRamBegin(0) :
                                local || cartArchive.reserve() ? 0 : -2;
            if (staging) {
                printf("airdrop: could not prepare ROM staging (%d)\n", staging);
                receiveError = staging == -2 ? "RECEIVER OUT OF MEMORY" : "GAME STORAGE BUSY";
                conn.response("503 Service Unavailable");
                return false;
            }
            if (!local && !recorded) recorded = recordTransfer(true);
            if (!identity(conn, false, !req.close)) {
                receiveError = "SENDER CONNECTION LOST";
                puts("airdrop: could not send approval response");
                return false;
            }
            permitted = peer;
            permissionUntil = esp_timer_get_time() + 20 * Second;
            conn.deadline = permissionUntil;
            puts("airdrop: approved, waiting for upload");
            return !req.close;
        } else if (!strcmp(req.route, "/Upload")) {
            if (!(ramHeld || cartArchive.row || (local && toCartridge())) || !fromApprovedPeer(peer)) {
                conn.response("403 Forbidden");
                return false;
            }
            if (!local) {
                // The approved socket owns this transfer. Finder can still open
                // discovery sockets while the receive worker is busy. Close the
                // listener and its backlog so those sockets cannot retain packets.
                close(listener);
                listener = -1;
            }
            permissionUntil = 0;
            conn.beginUpload();
            state = AirDropReceiving;
            puts("airdrop: receiving upload");
            if (local) {
                stageLocal(body, req);
                return false;
            }
            if (toCartridge()) {
                expectedBytes = req.length;
                const int received = cartArchive.receive(body);
                if (received < 0) {
                    if (stop) return false;
                    const bool timedOut = !conn.active();
                    const bool noMemory = conn.readError == MBEDTLS_ERR_SSL_ALLOC_FAILED;
                    receiveError = timedOut ? "ROM UPLOAD TIMED OUT" : noMemory ? "RECEIVER OUT OF MEMORY" :
                                   conn.readError ? "SENDER CONNECTION LOST" : "COULD NOT STAGE UPLOAD";
                    printf("airdrop: could not stage upload after %lu bytes (HTTP %s, %lu remaining, TLS %d)\n",
                           static_cast<unsigned long>(body.consumed), body.readStage,
                           static_cast<unsigned long>(body.remaining), conn.readError);
                    conn.finishUpload(timedOut ? "408 Request Timeout" : noMemory ? "503 Service Unavailable" :
                                      "422 Unprocessable Content");
                    return false;
                }
                if (received == 1) {
                    printf("airdrop: received %lu archive bytes\n", static_cast<unsigned long>(cartArchive.size));
                    if (conn.finishUpload("200 OK")) {
                        cartArchive.ready = true;
                        receivedBytes = 0;
                        expectedBytes = 0;
                        state = AirDropUnpackingCartridge;
                    } else {
                        receiveError = "SENDER CONNECTION LOST";
                    }
                    return false;
                }
            }
            Transfer transfer{&body, toCartridge() ? &cartArchive : nullptr, {}};
            transfer.ramHeld = true;
            ramHeld = false;
            const int staging = toCartridge() ? CfRc_AirDropRamBegin(1) : 0;
            const auto result = staging == -2 ? AirDropArchiveResult::NoMemory :
                                staging ? AirDropArchiveResult::Invalid : transfer.decode();
            if (result == AirDropArchiveResult::Ok && transfer.finish()) {
                state = AirDropSaving;
                if (conn.finishUpload("200 OK")) {
                    game = transfer.game;
                    transfer.ramHeld = false;
                } else {
                    receiveError = "SENDER CONNECTION LOST";
                }
            } else {
                if (stop) return false;
                const bool noMemory = result == AirDropArchiveResult::NoMemory ||
                                      conn.readError == MBEDTLS_ERR_SSL_ALLOC_FAILED;
                const bool timedOut = !conn.active();
                printf("airdrop: upload failed (%d), %lu archive bytes, %lu/%lu ROM bytes\n", int(result),
                       static_cast<unsigned long>(body.consumed),
                       static_cast<unsigned long>(transfer.written), static_cast<unsigned long>(transfer.game.size));
                if (noMemory) printf("airdrop: free heap %zu, largest block %zu during upload\n",
                                     heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                                     heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
                if (noMemory) receiveError = "RECEIVER OUT OF MEMORY";
                else if (timedOut) receiveError = "ROM UPLOAD TIMED OUT";
                else if (conn.readError) receiveError = "SENDER CONNECTION LOST";
                else receiveError = "COULD NOT RECEIVE ROM";
                conn.finishUpload(timedOut ? "408 Request Timeout" : noMemory ? "503 Service Unavailable" :
                                  "422 Unprocessable Content");
            }
        } else {
            conn.response("404 Not Found");
        }
        return false;
    }

    struct Pending {
        int fd = -1;
        int64_t accepted = 0;
        sockaddr_in6 peer{};
        bool hello = false;

        void closeSocket()
        {
            if (fd >= 0) close(fd);
            fd = -1;
        }
    };

    void listenForSenders(int &listener, int64_t end, bool local)
    {
        const int64_t handshakeTimeout = local ? HandshakeTimeout : AwdlHandshakeTimeout;
        std::array<Pending, PendingConnections> pending{};
        std::optional<Connection> connection;
        sockaddr_in6 peer{};
        int64_t accepted = 0;
        int64_t lastProgress = 0;
        int64_t handshakeStart = 0;
        int result = MBEDTLS_ERR_SSL_WANT_READ;
        bool tlsReady = false;
        bool awaitingUpload = false;
        while (!stop && !game.size && !cartArchive.ready && !receiveError && esp_timer_get_time() < std::max(end, permissionUntil)) {
            fd_set readable, writable;
            FD_ZERO(&readable);
            FD_ZERO(&writable);
            FD_SET(listener, &readable);
            int lastFd = listener;
            const int64_t beforePoll = esp_timer_get_time();
            if (permissionUntil && beforePoll >= permissionUntil) {
                receiveError = "UPLOAD DID NOT START";
                break;
            }
            const int64_t until = std::max(end, permissionUntil);
            for (auto &entry : pending) {
                if (entry.fd < 0) continue;
                if (beforePoll - entry.accepted >= HandshakeTimeout) {
                    entry.closeSocket();
                    continue;
                }
                if (!entry.hello) {
                    FD_SET(entry.fd, &readable);
                    lastFd = std::max(lastFd, entry.fd);
                }
            }
            if (connection && !connection->active()) {
                if (!stop && !awaitingUpload)
                    printf("airdrop: %s timed out\n", tlsReady ? "HTTP request" : "TLS handshake");
                connection.reset();
                awaitingUpload = false;
            }
            if (connection) {
                FD_SET(connection->fd, result == MBEDTLS_ERR_SSL_WANT_WRITE ? &writable : &readable);
                lastFd = std::max(lastFd, connection->fd);
            }
            timeval timeout{0, 100000};
            if (select(lastFd + 1, &readable, &writable, nullptr, &timeout) < 0) continue;
            const int64_t now = esp_timer_get_time();
            // Finder races TCP connections before choosing where to send its ClientHello.
            // Keep idle sockets out of mbedTLS so one stalled connection cannot block discovery.
            Pending *candidate = nullptr;
            for (auto &entry : pending) {
                if (entry.fd < 0) continue;
                if (!entry.hello && FD_ISSET(entry.fd, &readable)) {
                    uint8_t recordType;
                    const int count = recv(entry.fd, &recordType, sizeof recordType, MSG_PEEK);
                    entry.hello = count == 1 && recordType == MBEDTLS_SSL_MSG_HANDSHAKE;
                    if (!entry.hello && (count >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))) {
                        entry.closeSocket();
                        continue;
                    }
                }
                if (entry.hello && (!awaitingUpload || fromApprovedPeer(entry.peer)) &&
                    (!candidate || entry.accepted > candidate->accepted)) candidate = &entry;
            }
            const bool hasInput = connection && FD_ISSET(connection->fd, &readable);
            const bool hasIo = connection && (hasInput || FD_ISSET(connection->fd, &writable));
            if (connection && tlsReady && (hasIo || connection->offset < connection->pending ||
                                           mbedtls_ssl_check_pending(&connection->ssl))) {
                // Keep other TCP candidates until Finder uses the negotiated connection.
                // A completed TLS handshake may be a probe or an abandoned attempt.
                const bool requestBuffered = connection->offset < connection->pending;
                // Let handle reserve the record buffer before an approved upload reads.
                result = requestBuffered || fromApprovedPeer(peer) ? 1 : connection->readRecord();
                lastProgress = esp_timer_get_time();
                if (result > 0) {
                    for (auto &entry : pending) entry.closeSocket();
                    result = 0;
                    awaitingUpload = handle(*connection, peer, until, listener);
                    if (!awaitingUpload) connection.reset();
                    if (listener < 0) break;
                } else if (result != MBEDTLS_ERR_SSL_WANT_READ && result != MBEDTLS_ERR_SSL_WANT_WRITE) {
                    connection.reset();
                    awaitingUpload = false;
                }
            } else if (hasIo && !tlsReady) {
                result = connection->handshake();
                lastProgress = esp_timer_get_time();
            } else if (candidate && (!connection || awaitingUpload ||
                                     ((tlsReady || candidate->accepted > accepted) && now - lastProgress >= HandshakeIdle))) {
                awaitingUpload = false;
                tlsReady = false;
                connection.emplace(candidate->fd, std::min(until, now + handshakeTimeout));
                candidate->fd = -1;
                peer = candidate->peer;
                accepted = candidate->accepted;
                handshakeStart = now;
                result = connection->start(server);
                // Cryptography can consume much of an AWDL cycle. Start the
                // socket idle timer after mbedTLS yields for network I/O.
                lastProgress = esp_timer_get_time();
            }
            if (connection && !tlsReady && result == 0) {
                tlsReady = true;
                // The peer may still be waiting for our final TLS flight.
                // Start the HTTP request deadline when TLS hands it off.
                connection->deadline = std::min(until, lastProgress + RequestTimeout);
                printf("airdrop: TLS ready in %lu ms, %lu ms processing\n",
                       static_cast<unsigned long>((lastProgress - handshakeStart) / 1000),
                       static_cast<unsigned long>(connection->handshakeWork / 1000));
            } else if (connection && !tlsReady && result != MBEDTLS_ERR_SSL_WANT_READ &&
                       result != MBEDTLS_ERR_SSL_WANT_WRITE) {
                printf("airdrop: TLS handshake failed (%d)\n", result);
                connection.reset();
            }
            if (!FD_ISSET(listener, &readable)) continue;
            for (size_t i = 0; i < pending.size(); ++i) {
                Pending incoming;
                if (local) {
                    sockaddr_in address{};
                    socklen_t size = sizeof address;
                    incoming.fd = accept(listener, reinterpret_cast<sockaddr *>(&address), &size);
                    // Represent both kinds of peer in the same approval record.
                    incoming.peer.sin6_family = AF_INET6;
                    incoming.peer.sin6_addr.s6_addr[10] = incoming.peer.sin6_addr.s6_addr[11] = 0xff;
                    memcpy(&incoming.peer.sin6_addr.s6_addr[12], &address.sin_addr, sizeof address.sin_addr);
                } else {
                    socklen_t size = sizeof incoming.peer;
                    incoming.fd = accept(listener, reinterpret_cast<sockaddr *>(&incoming.peer), &size);
                }
                if (incoming.fd < 0) break;
                mbedtls_net_context net{incoming.fd};
                if (mbedtls_net_set_nonblock(&net)) {
                    incoming.closeSocket();
                    continue;
                }
                const int one = 1;
                setsockopt(incoming.fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
                incoming.accepted = esp_timer_get_time();
                auto slot = std::min_element(pending.begin(), pending.end(), [](const Pending &a, const Pending &b) {
                    if ((a.fd < 0) != (b.fd < 0)) return a.fd < 0;
                    return a.accepted < b.accepted;
                });
                slot->closeSocket();
                *slot = incoming;
            }
        }
        for (auto &entry : pending) entry.closeSocket();
    }

    bool run(bool local)
    {
        const int tlsError = server.init();
        if (tlsError) {
            printf("airdrop: TLS setup failed (%d)\n", tlsError);
            return false;
        }
        AwdlIdentity id;
        sockaddr_in station{};
        sockaddr_in6 direct{};
        const sockaddr *address;
        socklen_t addressLength;
        if (local) {
            station.sin_family = AF_INET;
            station.sin_port = htons(AirDropPort);
            if (inet_pton(AF_INET, localAddress, &station.sin_addr) != 1) return false;
            address = reinterpret_cast<const sockaddr *>(&station);
            addressLength = sizeof station;
            uint8_t hash[32];
            cf_sha256_t ctx;
            cf_sha256_init(&ctx);
            cf_sha256_update(&ctx, server.cert.raw.p, server.cert.raw.len);
            cf_sha256_final(&ctx, hash);
            hexBytes(localCode, hash, (sizeof localCode - 1) / 2);
        } else {
            awdl_identity(&id);
            direct.sin6_family = AF_INET6;
            direct.sin6_port = htons(AirDropPort);
            memcpy(&direct.sin6_addr, id.ll, sizeof id.ll);
            direct.sin6_scope_id = awdl_netif_index();
            address = reinterpret_cast<const sockaddr *>(&direct);
            addressLength = sizeof direct;
        }
        int listener = socket(address->sa_family, SOCK_STREAM, IPPROTO_TCP);
        if (listener < 0) return false;
        mbedtls_net_context net{listener};
        const int one = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(listener, address, addressLength) ||
            listen(listener, PendingConnections) || mbedtls_net_set_nonblock(&net)) {
            printf("airdrop: cannot listen on %s (%d)\n", local ? "local Wi-Fi" : "AWDL", errno);
            close(listener);
            return false;
        }
        if (!local) AirDropStartDiscovery(id);
        state = AirDropListening;
        const int64_t end = esp_timer_get_time() + 120 * Second;
        listenForSenders(listener, end, local);
        if (listener >= 0) close(listener);
        if (!local) AirDropStopDiscovery();
        return game.size != 0 || cartArchive.ready;
    }
};

bool verifyStagedCartridge(const AirDropGame &game)
{
    if (CfRc_RamReadBegin()) return false;
    cf_sha256_t hash;
    cf_sha256_init(&hash);
    uint8_t block[1024];
    for (uint32_t off = 0; off < game.size; off += sizeof block) {
        const uint32_t bytes = std::min<uint32_t>(sizeof block, game.size - off);
        const int error = CfRc_PsramRead(CF_RC_ROM_BASE + off, block, bytes);
        if (error) {
            printf("airdrop: staged ROM read failed at %lu (%d)\n", static_cast<unsigned long>(off), error);
            return false;
        }
        cf_sha256_update(&hash, block, bytes);
        cartridgeProgress = (100u * (off + bytes)) / game.size;
    }
    uint8_t sha[32];
    cf_sha256_final(&hash, sha);
    return memcmp(sha, game.sha, sizeof sha) == 0;
}

AirDropSaveResult saveToCartridge(const AirDropGame &game, bool verified)
{
    using Result = AirDropSaveResult;
    if (!game.fitsCartridge) {
        saveError = "ROM DOES NOT MATCH DEVDAY MBC5";
        CfRc_AirDropRamDiscard();
        return Result::Failed;
    }
    // Check every byte after closing the wireless session and before asking
    // the owner to replace the game. Uploads only sample the PSRAM readback.
    if (!verified && !verifyStagedCartridge(game)) {
        saveError = "STAGED ROM CHECK FAILED";
        CfRc_AirDropRamDiscard();
        return Result::Failed;
    }
    printf("airdrop: verified %lu staged ROM bytes; awaiting cartridge overwrite confirmation\n",
           static_cast<unsigned long>(game.size));
    const int64_t deadline = esp_timer_get_time() + 60 * Second;
    snprintf(cartridgeTitle, sizeof cartridgeTitle, "%s", game.title);
    cartridgeProgress = 0;
    state = AirDropConfirmCartridge;
    while (!stop && state == AirDropConfirmCartridge && esp_timer_get_time() < deadline)
        vTaskDelay(pdMS_TO_TICKS(50));
    if (stop || state != AirDropWritingCartridge) {
        auto pending = AirDropConfirmCartridge;
        state.compare_exchange_strong(pending, AirDropSaving);
        saveError = "CARTRIDGE WRITE EXPIRED";
        CfRc_AirDropRamDiscard();
        return Result::Failed;
    }
    const char *error = CfDev_AirDropCartWrite(game.size, game.crc, game.sha, game.title,
                                              [](int percent) { cartridgeProgress = std::min(percent, 99); });
    if (error) {
        saveError = error;
        CfRc_RamRelease();
        return Result::Failed;
    }
    return Result::SavedCartridge;
}

bool unpackCartridgeArchive(CartridgeArchive &archive, AirDropGame &game)
{
    UnpackHistory history;
    Transfer transfer{nullptr, &archive, {}};
    transfer.ramHeld = true;
    const int staging = CfRc_AirDropRamBegin(1);
    if (staging) {
        receiveError = staging == -2 ? "RECEIVER OUT OF MEMORY" : "GAME STORAGE BUSY";
        return false;
    }
    history.reserve();
    transfer.history = &history;
    const auto result = transfer.decode();
    if (result != AirDropArchiveResult::Ok || !transfer.finish()) {
        receiveError = result == AirDropArchiveResult::NoMemory ? "RECEIVER OUT OF MEMORY" : "COULD NOT UNPACK ROM";
        printf("airdrop: archive decode failed (%d) at %lu/%lu archive bytes\n", int(result),
               static_cast<unsigned long>(archive.position), static_cast<unsigned long>(archive.size));
        return false;
    }
    game = transfer.game;
    transfer.ramHeld = false;
    return true;
}

void worker(void *)
{
    AirDropGame game;
    CartridgeArchive cartArchive;
    bool recorded = false;
    const auto target = destination.load();
    if (radioNeedsCleanup && awdl_end() == ESP_OK) {
        radioNeedsCleanup = false;
        NW_RecvHold(false);
        CWL_NetHold(false);
    }
    const int64_t libraryDeadline = esp_timer_get_time() + 4 * Second;
    while (!stop && CfRc_LibBusy() && esp_timer_get_time() < libraryDeadline)
        vTaskDelay(pdMS_TO_TICKS(50));
    unsigned major = 0, minor = 0;
    if (!radioNeedsCleanup && !stop && !CWL_NetHeld() && !CWL_CartHeld() && !NW_RecvHeld() &&
        !CfDev_AirDropBusy(target == AirDropCartridge) && !CfRc_Playing() &&
        CfDev_FpgaVersion(&major, &minor) && major == 18 && minor >= CF_RC_FPGA_MINOR && !CfDev_FpgaRecovery()) {
        const bool local = localMode.load();
        if (local) CWL_RecvHold(true);
        else CWL_NetHold(true);
        NW_RecvHold(true);
        CfRc_Trim();
        Sd_Lend();
        const bool quiet = CwlOnline_Quiet(5000) && NW_DropClient(5000);
        esp_err_t error = ESP_ERR_INVALID_STATE;
        if (quiet && !stop) {
            (void)CfRc_LibNetClose();
            (void)CfRc_LibSettle(1500);
            if (local) {
                const int64_t joinDeadline = esp_timer_get_time() + 25 * Second;
                while (!stop && esp_timer_get_time() < joinDeadline && (!CWL_RecvHeld() || !CWL_IsOnline()))
                    vTaskDelay(pdMS_TO_TICKS(100));
                if (!stop && CWL_RecvHeld() && CWL_IsOnline()) {
                    CWL_GetIpText(localAddress, sizeof localAddress);
                    error = *localAddress ? ESP_OK : ESP_ERR_INVALID_STATE;
                }
                if (error != ESP_OK) receiveError = "JOIN WI-FI IN SYSTEM";
            } else {
                error = CWL_WifiDriverInit();
                if (error == ESP_OK) error = awdl_begin();
            }
        }
        bool verified = false;
        if (error == ESP_OK) {
            radioNeedsCleanup = !local;
            printf("airdrop: free heap %zu bytes after Wi-Fi start\n",
                   heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            {
                Receiver receiver(game, cartArchive);
                receiver.run(local);
                verified = receiver.verified;
                recorded = receiver.recorded;
            }
            printf("airdrop: receiver stack margin %u bytes\n", unsigned(uxTaskGetStackHighWaterMark(nullptr)));
            if (!local && awdl_end() == ESP_OK) radioNeedsCleanup = false;
        } else {
            printf("airdrop: radio start failed: %s\n", esp_err_to_name(error));
        }
        if (!radioNeedsCleanup) {
            if (cartArchive.ready && !stop && unpackCartridgeArchive(cartArchive, game)) state = AirDropSaving;
            // Close the station session before using the cartridge writer's heap.
            // NetHold also keeps the MCU awake while the confirmation is displayed.
            if (local && game.size) CWL_NetHold(true);
            if (local && game.size && !CWL_RecvHeld()) {
                if (target == AirDropCartridge) CfRc_AirDropRamDiscard();
                else CfRc_RamRelease();
                saveError = "WI-FI DID NOT CLOSE";
                saveResult = AirDropSaveResult::Failed;
            } else if (game.size) {
                saveResult = target == AirDropCartridge ? saveToCartridge(game, verified) : AirDropStore(game, target);
            }
            NW_RecvHold(false);
            if (local) CWL_RecvHold(false);
            if (!local || game.size) CWL_NetHold(false);
        } else {
            if (!receiveError) receiveError = "WI-FI DID NOT CLOSE";
            if (game.size) {
                if (target == AirDropCartridge) CfRc_AirDropRamDiscard();
                else CfRc_RamRelease();
                saveError = "WI-FI DID NOT CLOSE";
                saveResult = AirDropSaveResult::Failed;
            }
        }
    } else if (!stop) {
        if (CfRc_LibBusy()) receiveError = "GAME LIBRARY BUSY";
        puts("airdrop: busy or RAM cart unavailable");
    }
    cartArchive.release();
    if (recorded) recordTransfer(false);
    if (radioNeedsCleanup) puts("airdrop: radio teardown incomplete");
    if (game.size) {
        using Result = AirDropSaveResult;
        const auto result = saveResult.load();
        const bool complete = result == Result::SavedDevice || result == Result::AlreadyOnDevice ||
                              result == Result::SavedCard || result == Result::PlayRequested || result == Result::SavedCartridge;
        printf("airdrop: %s\n", NwAirDrop_ResultText());
        const bool canceled = stop && target == AirDropCartridge;
        state = canceled ? AirDropIdle : complete ? AirDropComplete : AirDropSaveFailed;
    } else {
        if (!stop && !receiveError && state == AirDropApproved) receiveError = "UPLOAD DID NOT START";
        if (receiveError && !stop) printf("airdrop: %s\n", receiveError.load());
        state = stop && !radioNeedsCleanup ? AirDropIdle : AirDropFailed;
    }
    vTaskDelete(nullptr);
}

int command(int argc, char **argv)
{
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "status"))) {
        const auto current = state.load();
        printf("airdrop: state %d, free heap %zu, largest heap block %zu\n", int(current),
               heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
               heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        if (current == AirDropReceiving || current == AirDropUnpackingCartridge)
            printf("airdrop: progress %d%% (%lu/%lu bytes)\n", NwAirDrop_Progress(),
                   static_cast<unsigned long>(receivedBytes.load()), static_cast<unsigned long>(expectedBytes.load()));
        if (toCartridge() && (current == AirDropSaving || current == AirDropWritingCartridge))
            printf("airdrop: progress %d%%\n", NwAirDrop_Progress());
        if (current == AirDropApproved || current == AirDropListening || current == AirDropPending || current == AirDropReceiving) {
            if (localMode) {
                printf("airdrop: local %s:%u code %s\n", localAddress, AirDropPort, localCode);
                return 0;
            }
            struct AwdlStatus link;
            awdl_status_read(&link);
            AwdlIdentity identity;
            awdl_identity(&identity);
            printf("airdrop: AWDL %s, peers %ld, synchronized %d, channel windows 0x%04x, "
                   "frames %lu, frame errors %lu, DNS sent %lu, DNS errors %lu, unsolicited %u\n",
                   identity.instance, long(link.peers), int(link.locked), unsigned(link.ch6_mask),
                   static_cast<unsigned long>(link.mif_sent), static_cast<unsigned long>(link.tx_errors),
                   static_cast<unsigned long>(awdl_tx_now_count()),
                   static_cast<unsigned long>(awdl_tx_now_errors()), AirDropAnnouncements());
            struct AwdlDiag packets;
            awdl_diag_read(&packets, false);
            printf("airdrop: AWDL unicast RX %lu, neighbor requests %lu, netif RX %lu (%lu alloc failures), "
                   "RX queue drops %lu (%lu unicast), netif TX %lu, unicast TX errors %lu, TX queue drops %lu\n",
                   static_cast<unsigned long>(packets.to_us),
                   static_cast<unsigned long>(packets.ns_to_us),
                   static_cast<unsigned long>(packets.netif_rx),
                   static_cast<unsigned long>(packets.netif_rx_alloc_fail),
                   static_cast<unsigned long>(packets.ring_drop),
                   static_cast<unsigned long>(packets.ring_unicast_drop),
                   static_cast<unsigned long>(packets.netif_tx_sent),
                   static_cast<unsigned long>(packets.netif_tx_err_ucast),
                   static_cast<unsigned long>(packets.netif_txq_drop));
        }
        if (*NwAirDrop_ResultText()) puts(NwAirDrop_ResultText());
        return 0;
    }
    if (argc >= 2 && argc <= 3 && (!strcmp(argv[1], "start") || !strcmp(argv[1], "local"))) {
        const bool local = !strcmp(argv[1], "local");
        if (argc == 2 || !strcmp(argv[2], "auto")) return NwAirDrop_Start(AirDropAuto, local);
        if (!strcmp(argv[2], "device")) return NwAirDrop_Start(AirDropDevice, local);
        if (!strcmp(argv[2], "sd")) return NwAirDrop_Start(AirDropSdCard, local);
        if (!strcmp(argv[2], "play")) return NwAirDrop_Start(AirDropPlayNow, local);
        if (!strcmp(argv[2], "cart")) return NwAirDrop_Start(AirDropCartridge, local);
    }
    if (argc == 2) {
        if (!strcmp(argv[1], "accept")) { NwAirDrop_Approve(); return 0; }
        if (!strcmp(argv[1], "stop")) { NwAirDrop_Cancel(); return 0; }
    }
    puts("usage: airdrop [start|local] [auto|device|sd|play|cart], or airdrop [accept|status|stop]");
    return 1;
}

} // namespace

AirDropState NwAirDrop_State(void) { return state; }
AirDropDestination NwAirDrop_Destination(void) { return destination; }
unsigned NwAirDrop_ReceivedBytes(void) { return receivedBytes.load(); }

int NwAirDrop_Progress(void)
{
    const auto current = state.load();
    if (current == AirDropWritingCartridge || (current == AirDropSaving && toCartridge())) return cartridgeProgress;
    const auto total = expectedBytes.load();
    return total ? int(100 * std::min(receivedBytes.load(), total) / total) : -1;
}

const char *NwAirDrop_ResultText(void)
{
    if (state == AirDropFailed) {
        const char *error = receiveError;
        return error ? error : "";
    }
    using Result = AirDropSaveResult;
    switch (saveResult.load()) {
    case Result::None: return "";
    case Result::SavedDevice: return "SAVED ON CHROMATIC";
    case Result::AlreadyOnDevice: return "ALREADY ON CHROMATIC";
    case Result::SavedCard: return "SAVED TO SD CARD";
    case Result::SavedCartridge: return "WRITTEN TO CARTRIDGE";
    case Result::PlayRequested: return "PLAY IN RAM";
    case Result::NoLibrary: return "NO CHROMATIC LIBRARY";
    case Result::LibraryFull: return "CHROMATIC LIBRARY FULL";
    case Result::NoCard: return "NO SD CARD";
    case Result::CardReadOnly: return "SD CARD IS READ ONLY";
    case Result::LibraryFullNoCard: return "LIBRARY FULL / NO CARD";
    case Result::Failed: {
        const char *error = saveError;
        return error ? error : "STORAGE WRITE FAILED";
    }
    }
    return "";
}

int NwAirDrop_Active(void)
{
    return activeState(state.load());
}

int NwAirDrop_CartridgeSupported(void) { return CfDev_AirDropCartSupported(); }
const char *NwAirDrop_CartridgeTitle(void) { return cartridgeTitle; }

int NwAirDrop_Local(void) { return localMode; }
const char *NwAirDrop_LocalAddress(void) { return localAddress; }
const char *NwAirDrop_LocalCode(void) { return localCode; }

int NwAirDrop_Start(AirDropDestination target, int local)
{
    auto previous = state.load();
    if (target < AirDropAuto || target >= AirDropDestinationCount || activeState(previous)) return 1;
    if (target == AirDropCartridge && !NwAirDrop_CartridgeSupported()) {
        puts("airdrop: DevDay flash profile is unavailable");
        return 1;
    }
    if (!state.compare_exchange_strong(previous, AirDropStarting)) return 1;
    destination = target;
    localMode = local != 0;
    saveResult = AirDropSaveResult::None;
    receiveError = nullptr;
    saveError = nullptr;
    receivedBytes = 0;
    expectedBytes = 0;
    cartridgeProgress = 0;
    stop = false;
    // Keep native AirDrop's TLS work off the core that services AWDL radio windows.
    // The worker also decodes ROMs while nested below the HTTP handlers.
    const BaseType_t core = local ? tskNO_AFFINITY : 0;
    if (xTaskCreatePinnedToCore(worker, "airdrop", 12288, nullptr, 3, nullptr, core) != pdPASS) {
        receiveError = "RECEIVER OUT OF MEMORY";
        state = AirDropFailed;
        return 1;
    }
    return 0;
}

void NwAirDrop_Approve(void)
{
    auto pending = AirDropPending;
    state.compare_exchange_strong(pending, AirDropApproved);
}

void NwAirDrop_ConfirmCartridge(void)
{
    auto pending = AirDropConfirmCartridge;
    state.compare_exchange_strong(pending, AirDropWritingCartridge);
}

void NwAirDrop_Cancel(void)
{
    auto previous = state.load();
    if (previous == AirDropSaving || previous == AirDropWritingCartridge) return;
    stop = true;
    if (previous == AirDropComplete || previous == AirDropFailed || previous == AirDropSaveFailed)
        state.compare_exchange_strong(previous, AirDropIdle);
}

void NwAirDrop_MenuClosed(void)
{
    const auto current = state.load();
    if (current == AirDropStarting || current == AirDropListening || current == AirDropPending ||
        current == AirDropConfirmCartridge)
        NwAirDrop_Cancel();
}

extern "C" void NwAirDrop_Register(void)
{
    recoverTransfer();
    esp_console_cmd_t cmd{};
    cmd.command = "airdrop";
    cmd.help = "Receive a ROM over AirDrop: airdrop start [auto|device|sd|play|cart]";
    cmd.func = &command;
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}
