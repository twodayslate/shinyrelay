// Adapted from ESP32Drop under the 0BSD license in vendor/LICENSE-ESP32Drop.
#include <atomic>
#include <cstdio>
#include <cstring>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "vendor/awdl/port/awdl_port_esp32.h"
#include "vendor/protocol/ad_dnssd.h"
#include "vendor/protocol/ad_service.h"

namespace {
AwdlIdentity g_id;
// IPv6 and UDP headers, followed by the six uncompressed DNS records below.
constexpr size_t MaxInstanceLabel = sizeof g_id.instance - 1;
constexpr size_t ServiceNameBytes = sizeof "_airdrop._tcp.local" + 1;
constexpr size_t InstanceNameBytes = 1 + MaxInstanceLabel + ServiceNameBytes;
constexpr size_t HostNameBytes = MaxInstanceLabel + sizeof ".local" + 1;
constexpr size_t MaxDnsReply = 12 + 6 * 10 + ServiceNameBytes + 5 * InstanceNameBytes +
                               4 * HostNameBytes + 6 + sizeof AD_AIRDROP_TXT + 16 + 7 + 7;
uint8_t reply[AWDL_TX_HEADROOM + 48 + MaxDnsReply];
size_t replyLength;
AdDnssdOwn own;
constexpr size_t MaxPeers = 8;
constexpr uint32_t RepeatAnnouncementMs = 2000;
constexpr uint32_t NearbyReplyMs = 100;
struct Peer {
    uint8_t mac[6];
    uint32_t advertised;
};
Peer peers[MaxPeers];
size_t peerCount, nextPeer;
uint32_t lastAnnouncement;
std::atomic_bool stopping, replying, announcing;
std::atomic<unsigned> advertisements;
size_t nextGoodbye, goodbyesLeft;
std::atomic_bool goodbyeDone;
std::atomic<unsigned> goodbyesSent;

static uint8_t *put_dnsname(uint8_t *p, const char *name) {
  while (*name) {
    const char *dot = strchr(name, '.');
    int len = dot ? (int)(dot - name) : (int)strlen(name);
    *p++ = (uint8_t)len;
    memcpy(p, name, len); p += len;
    if (!dot) break;
    name = dot + 1;
  }
  *p++ = 0x00;
  return p;
}

static uint16_t udp6_checksum(const uint8_t *src, const uint8_t *dst,
                              const uint8_t *udp, int udplen) {
  uint32_t sum = 0;
  for (int i = 0; i < 16; i += 2) sum += (src[i] << 8) | src[i + 1];
  for (int i = 0; i < 16; i += 2) sum += (dst[i] << 8) | dst[i + 1];
  sum += (uint32_t)udplen;
  sum += 17;
  for (int i = 0; i + 1 < udplen; i += 2) sum += (udp[i] << 8) | udp[i + 1];
  if (udplen & 1) sum += udp[udplen - 1] << 8;
  while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
  uint16_t ck = ~sum;
  return ck ? ck : 0xffff;
}

static void put_ttl(uint8_t *&p, uint16_t ttl) {
  *p++ = 0; *p++ = 0;
  *p++ = ttl >> 8; *p++ = ttl & 0xff;
}

static int build_mdns_msg(uint8_t *d, bool goodbye) {
  uint8_t *p = d;
  const uint16_t ttl = goodbye ? 0 : AD_DNSSD_TTL;
  *p++ = 0; *p++ = 0;
  *p++ = 0x84; *p++ = 0x00;
  *p++ = 0; *p++ = 0;
  *p++ = 0; *p++ = 6;

  *p++ = 0; *p++ = 0;
  *p++ = 0; *p++ = 0;
  char inst[48], host[24];
  snprintf(inst, sizeof(inst), "%s._airdrop._tcp.local", g_id.instance);
  snprintf(host, sizeof(host), "%s.local", g_id.instance);
  uint8_t *rl; uint8_t *rs;

  p = put_dnsname(p, "_airdrop._tcp.local");
  *p++ = 0; *p++ = 12; *p++ = 0x00; *p++ = 0x01;
  put_ttl(p, ttl);
  rl = p; p += 2; rs = p; p = put_dnsname(p, inst);
  { uint16_t n = p - rs; rl[0] = n >> 8; rl[1] = n; }

  p = put_dnsname(p, inst);
  *p++ = 0; *p++ = 33; *p++ = 0x80; *p++ = 0x01;
  put_ttl(p, ttl);
  rl = p; p += 2; rs = p;
  *p++ = 0; *p++ = 0; *p++ = 0; *p++ = 0;
  *p++ = AIRDROP_PORT >> 8; *p++ = AIRDROP_PORT & 0xff;
  p = put_dnsname(p, host);
  { uint16_t n = p - rs; rl[0] = n >> 8; rl[1] = n; }

  p = put_dnsname(p, inst);
  *p++ = 0; *p++ = 16; *p++ = 0x80; *p++ = 0x01;
  put_ttl(p, ttl);
  rl = p; p += 2; rs = p;
  const size_t txtLength = sizeof AD_AIRDROP_TXT - 1;
  *p++ = txtLength; memcpy(p, AD_AIRDROP_TXT, txtLength); p += txtLength;
  { uint16_t n = p - rs; rl[0] = n >> 8; rl[1] = n; }

  p = put_dnsname(p, host);
  *p++ = 0; *p++ = 28; *p++ = 0x80; *p++ = 0x01;
  put_ttl(p, ttl);
  *p++ = 0; *p++ = 16; memcpy(p, g_id.ll, 16); p += 16;

  p = put_dnsname(p, host);
  *p++ = 0; *p++ = 47; *p++ = 0x80; *p++ = 0x01;
  put_ttl(p, ttl);
  rl = p; p += 2; rs = p;
  p = put_dnsname(p, host);
  *p++ = 0x00; *p++ = 0x04; *p++ = 0x00; *p++ = 0x00; *p++ = 0x00; *p++ = 0x08;
  { uint16_t n = p - rs; rl[0] = n >> 8; rl[1] = n; }

  p = put_dnsname(p, inst);
  *p++ = 0; *p++ = 47; *p++ = 0x80; *p++ = 0x01;
  put_ttl(p, ttl);
  rl = p; p += 2; rs = p;
  p = put_dnsname(p, inst);
  *p++ = 0x00; *p++ = 0x05; *p++ = 0x00; *p++ = 0x00; *p++ = 0x80; *p++ = 0x00; *p++ = 0x40;
  { uint16_t n = p - rs; rl[0] = n >> 8; rl[1] = n; }

  return p - d;
}

static int build_mdns_ip6(uint8_t *frame, bool goodbye) {
  uint8_t *buf = frame + AWDL_TX_HEADROOM;
  static const uint8_t mip[16] = {0xff,0x02,0,0,0,0,0,0,0,0,0,0,0,0,0,0xfb};
  uint8_t *dns = buf + 48;
  int dlen   = build_mdns_msg(dns, goodbye);
  int udplen = 8 + dlen;

  uint8_t *p = buf;
  *p++ = 0x60; *p++ = 0x00; *p++ = 0x00; *p++ = 0x00;
  *p++ = (udplen >> 8) & 0xff; *p++ = udplen & 0xff;
  *p++ = 17; *p++ = 255;
  memcpy(p, g_id.ll, 16); p += 16;
  memcpy(p, mip, 16);     p += 16;
  uint8_t *udp = p;
  *p++ = 0x14; *p++ = 0xe9; *p++ = 0x14; *p++ = 0xe9;
  *p++ = (udplen >> 8) & 0xff; *p++ = udplen & 0xff;
  *p++ = 0x00; *p++ = 0x00;
  p += dlen;
  uint16_t ck = udp6_checksum(g_id.ll, mip, udp, udplen);
  udp[6] = ck >> 8; udp[7] = ck & 0xff;
  return (int)(p - buf);
}

Peer &rememberPeer(const uint8_t src[6])
{
    for (size_t i = 0; i < peerCount; ++i)
        if (memcmp(src, peers[i].mac, 6) == 0) return peers[i];
    auto &peer = peers[nextPeer];
    memcpy(peer.mac, src, 6);
    peer.advertised = 0;
    nextPeer = (nextPeer + 1) % MaxPeers;
    if (peerCount < MaxPeers) ++peerCount;
    return peer;
}

void announcePeer(const uint8_t src[6])
{
    if (!announcing) return;
    replying = true;
    if (!stopping && announcing) {
        const uint32_t now = esp_timer_get_time() / 1000;
        if (!lastAnnouncement || now - lastAnnouncement >= NearbyReplyMs) {
            auto &peer = rememberPeer(src);
            if (!peer.advertised || now - peer.advertised >= RepeatAnnouncementMs) {
                // Link-layer multicast data frames are rejected by the ESP32 AP
                // driver. Deliver the Bonjour announcement to the peer we
                // just heard without changing the multicast IPv6 destination.
                peer.advertised = lastAnnouncement = now;
                if (awdl_tx_ip6_now(src, reply, replyLength) == 0) ++advertisements;
            }
        }
    }
    replying = false;
}

void onFrame(void *, const uint8_t src[6], const uint8_t *ip, size_t length)
{
    if (length < 60 || ip[6] != 17 || ip[7] != 255 ||
        ip[42] != 0x14 || ip[43] != 0xe9 || memcmp(src, g_id.mac, 6) == 0) return;
    const size_t udpLength = (ip[44] << 8) | ip[45];
    if (udpLength < 20 || udpLength > length - 40) return;
    const uint8_t *dns = ip + 48;
    const int dnsLength = static_cast<int>(udpLength - 8);
    if (!ad_dnssd_asks_us(dns, dnsLength, &own)) return;

    replying = true;
    if (!stopping) {
        auto &peer = rememberPeer(src);
        if (!ad_dnssd_known_answer_suppresses(dns, dnsLength, &own)) {
            if (awdl_tx_ip6_now(src, reply, replyLength) == 0)
                peer.advertised = esp_timer_get_time() / 1000;
        }
    }
    replying = false;
}

void sendGoodbye()
{
    // AWDL's ESP32 driver accepts a unicast link destination for these mDNS packets.
    if (awdl_tx_ip6_now(peers[nextGoodbye].mac, reply, replyLength) == 0) ++goodbyesSent;
    nextGoodbye = (nextGoodbye + 1) % peerCount;
    if (--goodbyesLeft) awdl_on_next_mif(sendGoodbye);
    else goodbyeDone = true;
}
}

void AirDropStartDiscovery(const AwdlIdentity &identity)
{
    g_id = identity;
    own = {g_id.instance};
    peerCount = nextPeer = 0;
    lastAnnouncement = advertisements = 0;
    stopping = false;
    announcing = true;
    replyLength = build_mdns_ip6(reply, false);
    awdl_rx_tap_set(onFrame, nullptr);
    awdl_presence_tap_set(announcePeer);
    awdl_advertise_airdrop(true);
}

void AirDropPauseAnnouncements()
{
    announcing = false;
}

unsigned AirDropAnnouncements() { return advertisements; }

void AirDropStopDiscovery()
{
    stopping = true;
    awdl_advertise_airdrop(false);
    awdl_presence_tap_set(nullptr);
    awdl_rx_tap_set(nullptr, nullptr);
    const int64_t deadline = esp_timer_get_time() + 1500000;
    // The receive callback may still be using the shared frame buffer.
    while (replying && esp_timer_get_time() < deadline) vTaskDelay(1);
    if (replying || !peerCount) return;

    replyLength = build_mdns_ip6(reply, true);
    nextGoodbye = 0;
    goodbyesLeft = peerCount * 2;
    goodbyesSent = 0;
    goodbyeDone = false;
    awdl_on_next_mif(sendGoodbye);
    while (!goodbyeDone && esp_timer_get_time() < deadline) vTaskDelay(1);
    if (goodbyesSent) vTaskDelay(pdMS_TO_TICKS(30));
    printf("airdrop: DNS goodbye sent %u/%u\n", goodbyesSent.load(), unsigned(peerCount * 2));
}
