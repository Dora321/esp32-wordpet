#pragma once

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#include <cstring>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>

#include "duel_score.h"

enum EspNowPacketType : uint8_t {
  PKT_BEACON = 1,
  PKT_DUEL_INVITE = 2,
  PKT_DUEL_ACCEPT = 3,
  PKT_DUEL_SCORE = 4,
  PKT_VISIT_GIFT = 5,
  MSG_SCORE_ACK = 6,
};

struct __attribute__((packed)) EspNowPacket {
  char magic[4] = {'W', 'P', 'N', '3'};
  uint8_t type = PKT_BEACON;
  uint8_t stage = 0, branch = 0, decoMask = 0;
  uint16_t senderTag = 0;
  uint32_t duelSeed = 0;
  uint8_t roundIdx = 0;
  uint16_t giftWordIdx = 0;
  uint16_t answerMs = 0;
  uint32_t packCrc = 0;
};
static_assert(sizeof(EspNowPacket) == 23, "ESP-NOW wire packet layout changed");

struct EspNowEvent {
  EspNowPacket packet;
};

// Call the public methods from the application loop. Only reception runs on the Wi-Fi task.
class EspNowMulti {
public:
  EspNowMulti() = default;
  EspNowMulti(const EspNowMulti&) = delete;
  EspNowMulti& operator=(const EspNowMulti&) = delete;

  bool begin(uint8_t myStage, uint8_t myBranch, uint8_t myDeco, uint32_t myPackCrc) {
    if (active_) return true;
    if (WiFi.getMode() != WIFI_OFF || !WiFi.mode(WIFI_STA)) return false;
    uint8_t mac[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) != ESP_OK ||
        esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE) != ESP_OK || esp_now_init() != ESP_OK) {
      WiFi.mode(WIFI_OFF);
      return false;
    }
    if (!addPeer(broadcast_)) {
      esp_now_deinit();
      WiFi.mode(WIFI_OFF);
      return false;
    }

    local_ = {};
    local_.stage = myStage;
    local_.branch = myBranch;
    local_.decoMask = myDeco;
    local_.packCrc = myPackCrc;
    std::memcpy(localMac_, mac, sizeof(localMac_));
    local_.senderTag = tagFromMac(mac);
    beaconSent_ = false;
    portENTER_CRITICAL(&mux_);
    instance_ = this;
    portEXIT_CRITICAL(&mux_);
    if (esp_now_register_recv_cb(onRecv) != ESP_OK) {
      portENTER_CRITICAL(&mux_);
      instance_ = nullptr;
      portEXIT_CRITICAL(&mux_);
      esp_now_deinit();
      WiFi.mode(WIFI_OFF);
      return false;
    }
    active_ = true;
    return true;
  }

  void stop() {
    if (!active_) return;
    active_ = false;
    portENTER_CRITICAL(&mux_);
    instance_ = nullptr;
    found_ = false;
    lastPeerMessageMs_ = 0;
    peer_ = {};
    read_ = write_ = count_ = 0;
    portEXIT_CRITICAL(&mux_);
    esp_now_unregister_recv_cb();
    esp_now_deinit();
    WiFi.mode(WIFI_OFF);
  }

  void sendBeacon(uint32_t nowMs) {
    if (!active_ || (beaconSent_ && nowMs - lastBeaconMs_ < 600)) return;
    beaconSent_ = true;
    lastBeaconMs_ = nowMs;
    const EspNowPacket packet = makePacket(PKT_BEACON);
    sendTo(broadcast_, packet);
  }

  void sendDuelInvite(uint32_t seed) {
    local_.duelSeed = seed;
    sendToPeer(makePacket(PKT_DUEL_INVITE));
  }

  void sendDuelAccept(uint32_t seed) {
    local_.duelSeed = seed;
    sendToPeer(makePacket(PKT_DUEL_ACCEPT));
  }

  void sendDuelScore(uint8_t roundIdx, uint16_t answerMs, bool ack = false) {
    EspNowPacket packet = makePacket(ack ? MSG_SCORE_ACK : PKT_DUEL_SCORE);
    packet.roundIdx = roundIdx;
    packet.answerMs = answerMs;
    sendToPeer(packet);
  }

  void sendVisitGift(uint16_t wordIdx) {
    EspNowPacket packet = makePacket(PKT_VISIT_GIFT);
    packet.giftWordIdx = wordIdx;
    sendToPeer(packet);
  }

  bool popEvent(EspNowEvent& out) {
    portENTER_CRITICAL(&mux_);
    const bool available = count_ != 0;
    if (available) {
      out = events_[read_];
      read_ = (read_ + 1) % QUEUE_SIZE;
      --count_;
    }
    portEXIT_CRITICAL(&mux_);
    return available;
  }

  bool peerFound() const {
    portENTER_CRITICAL(&mux_);
    const bool found = found_;
    portEXIT_CRITICAL(&mux_);
    return found;
  }

  uint32_t lastPeerMessageMs() const {
    portENTER_CRITICAL(&mux_);
    const uint32_t last = lastPeerMessageMs_;
    portEXIT_CRITICAL(&mux_);
    return last;
  }

  uint16_t peerTag() const { return peerSnapshot().senderTag; }
  uint8_t peerStage() const { return peerSnapshot().stage; }
  uint8_t peerBranch() const { return peerSnapshot().branch; }
  uint8_t peerDeco() const { return peerSnapshot().decoMask; }
  uint32_t peerPackCrc() const { return peerSnapshot().packCrc; }

  bool localWinsTie() const {
    portENTER_CRITICAL(&mux_);
    const bool first = std::memcmp(localMac_, peerMac_, sizeof(localMac_)) < 0;
    portEXIT_CRITICAL(&mux_);
    return first;
  }

private:
  static constexpr uint8_t QUEUE_SIZE = 16;
  static constexpr uint8_t broadcast_[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  inline static portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  inline static EspNowMulti* instance_ = nullptr;

  bool active_ = false;
  bool beaconSent_ = false;
  uint32_t lastBeaconMs_ = 0;
  EspNowPacket local_;
  uint8_t localMac_[6]{};

  bool found_ = false;
  uint32_t lastPeerMessageMs_ = 0;
  EspNowPacket peer_;
  uint8_t peerMac_[6]{};
  EspNowEvent events_[QUEUE_SIZE];
  uint8_t read_ = 0, write_ = 0, count_ = 0;

  static uint16_t tagFromMac(const uint8_t* mac) {
    return (static_cast<uint16_t>(mac[4]) << 8) | mac[5];
  }

  static bool addPeer(const uint8_t* mac) {
    if (esp_now_is_peer_exist(mac)) return true;
    esp_now_peer_info_t peer{};
    std::memcpy(peer.peer_addr, mac, sizeof(peer.peer_addr));
    peer.ifidx = WIFI_IF_STA;
    peer.channel = 0;  // Use the STA interface's current channel.
    return esp_now_add_peer(&peer) == ESP_OK;
  }

  EspNowPacket makePacket(uint8_t type) const {
    EspNowPacket packet = local_;
    packet.type = type;
    return packet;
  }

  static void sendTo(const uint8_t* mac, const EspNowPacket& packet) {
    esp_now_send(mac, reinterpret_cast<const uint8_t*>(&packet), sizeof(packet));
  }

  void sendToPeer(const EspNowPacket& packet) {
    if (!active_) return;
    uint8_t mac[6];
    portENTER_CRITICAL(&mux_);
    const bool found = found_;
    if (found) std::memcpy(mac, peerMac_, sizeof(mac));
    portEXIT_CRITICAL(&mux_);
    if (found && addPeer(mac)) sendTo(mac, packet);
  }

  EspNowPacket peerSnapshot() const {
    portENTER_CRITICAL(&mux_);
    const EspNowPacket snapshot = peer_;
    portEXIT_CRITICAL(&mux_);
    return snapshot;
  }

  static void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (!info || !info->src_addr || !data || len != static_cast<int>(sizeof(EspNowPacket))) return;
    EspNowPacket packet;
    std::memcpy(&packet, data, sizeof(packet));
    if (std::memcmp(packet.magic, "WPN3", sizeof(packet.magic)) != 0 ||
        packet.type < PKT_BEACON || packet.type > MSG_SCORE_ACK ||
        packet.senderTag != tagFromMac(info->src_addr) ||
        ((packet.type == PKT_DUEL_SCORE || packet.type == MSG_SCORE_ACK) &&
         packet.roundIdx >= wp_duel::ROUND_COUNT)) return;
    const uint32_t nowMs = millis();
    portENTER_CRITICAL(&mux_);
    if (instance_) instance_->receive(info->src_addr, packet, nowMs);
    portEXIT_CRITICAL(&mux_);
  }

  // The first discovered console stays selected for the current multiplayer session.
  void receive(const uint8_t* mac, const EspNowPacket& packet, uint32_t nowMs) {
    if (std::memcmp(mac, localMac_, sizeof(localMac_)) == 0) return;
    if (found_ && std::memcmp(mac, peerMac_, sizeof(peerMac_)) != 0) return;
    const bool unchangedBeacon = found_ && packet.type == PKT_BEACON &&
                                 packet.stage == peer_.stage && packet.branch == peer_.branch &&
                                 packet.decoMask == peer_.decoMask && packet.packCrc == peer_.packCrc;
    if (!found_) {
      found_ = true;
      std::memcpy(peerMac_, mac, sizeof(peerMac_));
    }
    if (packet.type != PKT_VISIT_GIFT) lastPeerMessageMs_ = nowMs;
    peer_ = packet;
    if (unchangedBeacon || count_ == QUEUE_SIZE) return;
    events_[write_].packet = packet;
    write_ = (write_ + 1) % QUEUE_SIZE;
    ++count_;
  }
};
