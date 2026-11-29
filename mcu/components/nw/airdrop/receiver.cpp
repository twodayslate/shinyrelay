#include "receiver.h"
#include "archive.h"
#include "storage.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <strings.h>

#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/ssl_cache.h"
#include "mbedtls/x509_crt.h"
#include "vendor/awdl/port/awdl_port_esp32.h"
#include "vendor/protocol/ad_bplist.h"

extern "C" {
#include "cf_esp.h"
#include "cf_rc_dev.h"
#include "cwl.h"
#include "cwl_online.h"
#include "cwl_priv.h"
#include "nw_dev.h"
#include "sd.h"

int CfDev_FpgaVersion(unsigned *major, unsigned *minor);
int CfDev_FpgaRecovery(void);
int CfDev_ShareOthersBusy(void);
}

void AirDropStartDiscovery(const AwdlIdentity &identity);

namespace {

constexpr uint16_t AirDropPort = 8770;
constexpr uint32_t MaxBody = CF_RC_ROM_MAX + 128 * 1024;
constexpr int64_t Second = 1000000;
std::atomic<AirDropState> state{AirDropIdle};
std::atomic<AirDropDestination> destination{AirDropAuto};
std::atomic<AirDropSaveResult> saveResult{AirDropSaveResult::None};
std::atomic_bool stop;
std::atomic_bool approved;
bool radioNeedsCleanup; // Only accessed by the receive worker.

int randomBytes(void *, unsigned char *buffer, size_t size)
{
    esp_fill_random(buffer, size);
    return 0;
}

struct TlsServer {
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    mbedtls_ssl_config config;
    mbedtls_ssl_cache_context cache;

    TlsServer()
    {
        mbedtls_x509_crt_init(&cert);
        mbedtls_pk_init(&key);
        mbedtls_ssl_config_init(&config);
        mbedtls_ssl_cache_init(&cache);
    }

    ~TlsServer()
    {
        mbedtls_ssl_cache_free(&cache);
        mbedtls_ssl_config_free(&config);
        mbedtls_pk_free(&key);
        mbedtls_x509_crt_free(&cert);
    }

    int init()
    {
        int error = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
        if (error) return error;
        error = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), randomBytes, nullptr);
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
        if (!error) error = mbedtls_x509write_crt_der(&writer, der, sizeof der, randomBytes, nullptr);
        mbedtls_x509write_crt_free(&writer);
        if (error <= 0) return error ? error : -1;
        error = mbedtls_x509_crt_parse_der(&cert, der + sizeof der - error, error);
        if (error) return error;
        error = mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_SERVER,
                                           MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
        if (error) return error;
        mbedtls_ssl_conf_rng(&config, randomBytes, nullptr);
        mbedtls_ssl_conf_authmode(&config, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_min_tls_version(&config, MBEDTLS_SSL_VERSION_TLS1_2);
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
    uint8_t buffer[1024];
    size_t pending = 0;
    size_t offset = 0;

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

    bool handshake(TlsServer &server)
    {
        if (mbedtls_ssl_setup(&ssl, &server.config) || mbedtls_net_set_nonblock(&net)) return false;
        mbedtls_ssl_set_bio(&ssl, &net, mbedtls_net_send, mbedtls_net_recv, nullptr);
        int error;
        do {
            if (!active()) return false;
            error = mbedtls_ssl_handshake(&ssl);
            if (!waitForIo(error)) return false;
        } while (error == MBEDTLS_ERR_SSL_WANT_READ || error == MBEDTLS_ERR_SSL_WANT_WRITE);
        return error == 0;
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

    int read(uint8_t *dst, size_t size)
    {
        if (!active()) return -1;
        if (pending == offset) {
            int count;
            do {
                if (!active()) return -1;
                count = mbedtls_ssl_read(&ssl, buffer, sizeof buffer);
                if (!waitForIo(count)) return -1;
            } while (count == MBEDTLS_ERR_SSL_WANT_READ || count == MBEDTLS_ERR_SSL_WANT_WRITE);
            if (count <= 0) return -1;
            pending = count;
            offset = 0;
        }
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

    bool response(const char *status, const void *body = nullptr, size_t size = 0)
    {
        char header[160];
        const int length = snprintf(header, sizeof header,
            "HTTP/1.1 %s\r\nContent-Type: application/octet-stream\r\n"
            "Content-Length: %u\r\nConnection: close\r\n\r\n", status, unsigned(size));
        return write(header, length) && (!size || write(body, size));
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
    uint32_t length = 0;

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
            } else if (!strcasecmp(line, "Expect")) {
                if (strcasecmp(value, "100-continue")) return false;
                expect = true;
            }
        }
        return false;
    }
};

struct Body {
    Connection &conn;
    bool chunked;
    uint32_t remaining;
    uint32_t consumed = 0;
    bool boundary = false;
    bool end = false;

    int read(uint8_t *dst, size_t size)
    {
        if (end) return 0;
        if (!remaining) {
            if (!chunked) return 0;
            char line[128];
            if (boundary && (!conn.line(line, sizeof line) || *line)) return -1;
            if (!conn.line(line, sizeof line)) return -1;
            if (char *extension = strchr(line, ';')) *extension = 0;
            if (!number(line, 16, remaining) || remaining > MaxBody - consumed) return -1;
            if (!remaining) {
                for (unsigned i = 0; i < 16; ++i) {
                    if (!conn.line(line, sizeof line)) return -1;
                    if (!*line) { end = true; return 0; }
                }
                return -1;
            }
            boundary = true;
        }
        const int count = conn.read(dst, std::min<size_t>(remaining, size));
        if (count < 0) return -1;
        remaining -= count;
        consumed += count;
        return count;
    }
};

struct Transfer {
    Body body;
    AirDropGame game;
    uint32_t written = 0;
    bool ramHeld = false;
    uint8_t header[0x150] = {};

    ~Transfer()
    {
        if (ramHeld) CfRc_RamRelease();
    }

    static int read(void *context, uint8_t *dst, size_t size)
    {
        return static_cast<Transfer *>(context)->body.read(dst, size);
    }

    static bool begin(void *context, uint32_t size, const char *basename)
    {
        auto &game = static_cast<Transfer *>(context)->game;
        game.size = size;
        const char *extension = !strcasecmp(strrchr(basename, '.'), ".gbc") ? ".gbc" : ".gb";
        if (sdc_clean_file(basename, extension, game.file, sizeof game.file))
            snprintf(game.file, sizeof game.file, "game%s", extension);
        return true;
    }

    static bool write(void *context, const uint8_t *data, size_t size)
    {
        auto &self = *static_cast<Transfer *>(context);
        if (!self.body.conn.active()) return false;
        if (!self.ramHeld) {
            const size_t take = std::min<size_t>(size, sizeof self.header - self.written);
            memcpy(self.header + self.written, data, take);
            self.written += take;
            if (self.written < sizeof self.header) return true;
            const uint8_t *cart = self.header + 0x100;
            sdc_hdr_t info;
            if (!cf_header_ok(cart) || sdc_hdr_parse(self.header, self.game.size, &info) ||
                CfDev_ShareOthersBusy()) return false;
            cf_title_from_header(cart, self.game.title);
            self.game.saveSize = cf_lib_cart_save(info.type, info.ramsz);
            self.ramHeld = true;
            if (CfRc_RamBegin() || CfRc_RamPut(0, self.header, sizeof self.header)) return false;
            self.game.crc = cf_crc32(0, self.header, sizeof self.header);
            data += take;
            size -= take;
        }
        if (size && CfRc_RamPut(self.written, data, size)) return false;
        self.game.crc = cf_crc32(self.game.crc, data, size);
        self.written += size;
        return true;
    }

    bool finish()
    {
        return ramHeld && written == game.size && CfRc_RamEnd(game.size) == 0;
    }
};

struct Receiver {
    TlsServer server;
    AirDropGame &game;
    sockaddr_in6 permitted{};
    int64_t permissionUntil = 0;
    bool transferFailed = false;

    explicit Receiver(AirDropGame &game) : game(game) {}

    void identity(Connection &conn, bool discover)
    {
        const char capabilities[] = "{\"Version\":1}";
        const AdBplistKV fields[] = {
            {"ReceiverComputerName", AD_BP_STR, "Chromatic", 0, 0},
            {"ReceiverModelName", AD_BP_STR, "M5Stack", 0, 0},
            {"ReceiverMediaCapabilities", AD_BP_DATA, capabilities, sizeof capabilities - 1, 0},
        };
        uint8_t reply[320];
        const size_t size = ad_bplist_dict(reply, sizeof reply, fields, discover ? 3 : 2);
        if (size) conn.response("200 OK", reply, size);
        // Allow the sender's request body to reach its delimiter before TCP closes.
        conn.deadline = std::min(conn.deadline, esp_timer_get_time() + (discover ? 1 : 4) * Second);
    }

    void handle(int fd, const sockaddr_in6 &peer, int64_t until)
    {
        Connection conn(fd, std::min(until, esp_timer_get_time() + 12 * Second));
        Request req;
        if (!conn.handshake(server) || !req.parse(conn)) return;
        if (req.expect) {
            constexpr char Continue[] = "HTTP/1.1 100 Continue\r\n\r\n";
            if (!conn.write(Continue, sizeof Continue - 1)) return;
        }
        Body body{conn, req.chunked, req.length};
        if (!strcmp(req.route, "/Discover")) {
            identity(conn, true);
        } else if (!strcmp(req.route, "/Ask")) {
            if (esp_timer_get_time() < permissionUntil) {
                conn.response("409 Conflict");
                return;
            }
            approved = false;
            state = AirDropPending;
            char address[INET6_ADDRSTRLEN];
            inet_ntop(AF_INET6, &peer.sin6_addr, address, sizeof address);
            printf("airdrop: request from %s. Use airdrop accept to receive it.\n", address);
            conn.deadline = std::min(until, esp_timer_get_time() + 25 * Second);
            while (!approved && conn.active()) vTaskDelay(pdMS_TO_TICKS(25));
            state = AirDropListening;
            if (!approved || !conn.active()) {
                conn.deadline = esp_timer_get_time() + Second;
                conn.response("403 Forbidden");
                return;
            }
            permitted = peer;
            permissionUntil = esp_timer_get_time() + 20 * Second;
            identity(conn, false);
        } else if (!strcmp(req.route, "/Upload")) {
            if (esp_timer_get_time() >= permissionUntil ||
                memcmp(&peer.sin6_addr, &permitted.sin6_addr, sizeof peer.sin6_addr) ||
                peer.sin6_scope_id != permitted.sin6_scope_id) {
                conn.response("403 Forbidden");
                return;
            }
            permissionUntil = 0;
            conn.deadline = std::min(until + 90 * Second, esp_timer_get_time() + 90 * Second);
            state = AirDropReceiving;
            Transfer transfer{body, {}};
            AirDropArchiveIO io{&transfer, Transfer::read, Transfer::begin, Transfer::write};
            const auto result = AirDropReadArchive(io, CF_RC_ROM_MAX);
            if (result == AirDropArchiveResult::Ok && transfer.finish() && conn.response("200 OK")) {
                state = AirDropSaving;
                mbedtls_ssl_close_notify(&conn.ssl);
                game = transfer.game;
                transfer.ramHeld = false;
            } else {
                if (result == AirDropArchiveResult::NoMemory) conn.response("503 Service Unavailable");
                else conn.response("422 Unprocessable Content");
                transferFailed = true;
            }
            return;
        } else {
            conn.response("404 Not Found");
            return;
        }
        uint8_t discard[256];
        while (body.read(discard, sizeof discard) > 0) {}
    }

    bool run()
    {
        const int tlsError = server.init();
        if (tlsError) {
            printf("airdrop: TLS setup failed (%d)\n", tlsError);
            return false;
        }
        AwdlIdentity id;
        awdl_identity(&id);
        sockaddr_in6 addr{};
        addr.sin6_family = AF_INET6;
        addr.sin6_port = htons(AirDropPort);
        memcpy(&addr.sin6_addr, id.ll, sizeof id.ll);
        addr.sin6_scope_id = awdl_netif_index();
        int listener = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
        if (listener < 0) return false;
        const int one = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof addr) || listen(listener, 2)) {
            printf("airdrop: cannot listen on AWDL (%d)\n", errno);
            close(listener);
            return false;
        }
        AirDropStartDiscovery(id);
        state = AirDropListening;
        const int64_t end = esp_timer_get_time() + 120 * Second;
        while (!stop && !game.size && !transferFailed && esp_timer_get_time() < end) {
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(listener, &readable);
            timeval timeout{0, 200000};
            if (select(listener + 1, &readable, nullptr, nullptr, &timeout) <= 0) continue;
            sockaddr_in6 peer;
            socklen_t size = sizeof peer;
            int fd = accept(listener, reinterpret_cast<sockaddr *>(&peer), &size);
            if (fd >= 0) handle(fd, peer, end);
        }
        close(listener);
        return game.size != 0;
    }
};

void worker(void *)
{
    AirDropGame game;
    const auto target = destination.load();
    if (radioNeedsCleanup && awdl_end() == ESP_OK) {
        radioNeedsCleanup = false;
        NW_RecvHold(false);
        CWL_NetHold(false);
    }
    unsigned major = 0, minor = 0;
    if (!radioNeedsCleanup && !stop && !CWL_NetHeld() && !CWL_CartHeld() && !NW_RecvHeld() &&
        !CfDev_ShareOthersBusy() && !CfRc_Playing() &&
        CfDev_FpgaVersion(&major, &minor) && major == 18 && minor >= CF_RC_FPGA_MINOR && !CfDev_FpgaRecovery()) {
        CWL_NetHold(true);
        NW_RecvHold(true);
        CfRc_Trim();
        Sd_Lend();
        const bool quiet = CwlOnline_Quiet(5000) && NW_DropClient(5000);
        esp_err_t error = quiet && !stop ? CWL_WifiDriverInit() : ESP_ERR_INVALID_STATE;
        if (error == ESP_OK) error = awdl_begin();
        if (error == ESP_OK) {
            radioNeedsCleanup = true;
            {
                Receiver receiver(game);
                receiver.run();
            }
            if (awdl_end() == ESP_OK) radioNeedsCleanup = false;
        } else {
            printf("airdrop: radio start failed: %s\n", esp_err_to_name(error));
        }
        if (!radioNeedsCleanup) {
            if (game.size) saveResult = AirDropStore(game, target);
            NW_RecvHold(false);
            CWL_NetHold(false);
        } else if (game.size) {
            CfRc_RamRelease();
            saveResult = AirDropSaveResult::Failed;
        }
    } else if (!stop) {
        puts("airdrop: busy or RAM cart unavailable");
    }
    if (radioNeedsCleanup) puts("airdrop: radio teardown incomplete");
    if (game.size) {
        using Result = AirDropSaveResult;
        const auto result = saveResult.load();
        const bool complete = result == Result::SavedDevice || result == Result::AlreadyOnDevice ||
                              result == Result::SavedCard || result == Result::PlayRequested;
        printf("airdrop: %s\n", NwAirDrop_ResultText());
        state = complete ? AirDropComplete : AirDropSaveFailed;
    } else {
        state = stop && !radioNeedsCleanup ? AirDropIdle : AirDropFailed;
    }
    vTaskDelete(nullptr);
}

int command(int argc, char **argv)
{
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "status"))) {
        printf("airdrop: state %d, largest heap block %zu\n", int(state.load()),
               heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        if (*NwAirDrop_ResultText()) puts(NwAirDrop_ResultText());
        return 0;
    }
    if (argc >= 2 && argc <= 3 && !strcmp(argv[1], "start")) {
        if (argc == 2 || !strcmp(argv[2], "auto")) return NwAirDrop_Start(AirDropAuto);
        if (!strcmp(argv[2], "device")) return NwAirDrop_Start(AirDropDevice);
        if (!strcmp(argv[2], "sd")) return NwAirDrop_Start(AirDropSdCard);
        if (!strcmp(argv[2], "play")) return NwAirDrop_Start(AirDropPlayNow);
    }
    if (argc == 2) {
        if (!strcmp(argv[1], "accept")) { NwAirDrop_Approve(); return 0; }
        if (!strcmp(argv[1], "stop")) { NwAirDrop_Cancel(); return 0; }
    }
    puts("usage: airdrop start [auto|device|sd|play], or airdrop [accept|status|stop]");
    return 1;
}

} // namespace

AirDropState NwAirDrop_State(void) { return state; }
AirDropDestination NwAirDrop_Destination(void) { return destination; }

const char *NwAirDrop_ResultText(void)
{
    using Result = AirDropSaveResult;
    switch (saveResult.load()) {
    case Result::None: return "";
    case Result::SavedDevice: return "SAVED ON CHROMATIC";
    case Result::AlreadyOnDevice: return "ALREADY ON CHROMATIC";
    case Result::SavedCard: return "SAVED TO SD CARD";
    case Result::PlayRequested: return "PLAY IN RAM";
    case Result::NoLibrary: return "NO CHROMATIC LIBRARY";
    case Result::LibraryFull: return "CHROMATIC LIBRARY FULL";
    case Result::NoCard: return "NO SD CARD";
    case Result::CardReadOnly: return "SD CARD IS READ ONLY";
    case Result::LibraryFullNoCard: return "LIBRARY FULL / NO CARD";
    case Result::Failed: return "STORAGE WRITE FAILED";
    }
    return "";
}

int NwAirDrop_Active(void)
{
    const auto current = state.load();
    return current >= AirDropStarting && current <= AirDropSaving;
}

int NwAirDrop_Start(AirDropDestination target)
{
    auto previous = state.load();
    if (target < AirDropAuto || target >= AirDropDestinationCount ||
        (previous >= AirDropStarting && previous <= AirDropSaving)) return 1;
    if (!state.compare_exchange_strong(previous, AirDropStarting)) return 1;
    destination = target;
    saveResult = AirDropSaveResult::None;
    stop = false;
    if (xTaskCreate(worker, "airdrop", 10240, nullptr, 3, nullptr) != pdPASS) {
        state = AirDropFailed;
        return 1;
    }
    return 0;
}

void NwAirDrop_Approve(void)
{
    if (state == AirDropPending) approved = true;
}

void NwAirDrop_Cancel(void)
{
    auto previous = state.load();
    if (previous == AirDropSaving) return;
    stop = true;
    if (previous == AirDropComplete || previous == AirDropFailed || previous == AirDropSaveFailed)
        state.compare_exchange_strong(previous, AirDropIdle);
}

extern "C" void NwAirDrop_Register(void)
{
    esp_console_cmd_t cmd{};
    cmd.command = "airdrop";
    cmd.help = "Receive a ROM over AirDrop: airdrop start [auto|device|sd|play]";
    cmd.func = &command;
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}
