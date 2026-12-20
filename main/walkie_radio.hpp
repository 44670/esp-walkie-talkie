#pragma once

#include "walkie_protocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

class WalkieRadio {
public:
    struct Config {
        std::uint8_t channel = 6;
        walkie::protocol::Bssid bssid = walkie::protocol::kDefaultBssid;
        std::array<std::uint8_t, 6> destination = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

        walkie::protocol::Bssid channel_bssid() const {
            return walkie::protocol::channel_bssid(bssid, channel);
        }
    };

    struct RxPacket {
        std::array<std::uint8_t, 6> sender{};
        walkie::protocol::VoicePacket packet{};
        std::int8_t rssi = 0;
        std::uint32_t timestamp_us = 0;
    };

    struct Stats {
        std::uint32_t rx_received = 0;
        std::uint32_t rx_dropped = 0;
        std::uint32_t rx_invalid = 0;
        std::uint32_t tx_sent = 0;
        std::uint32_t tx_fail = 0;
    };

    bool begin();
    bool begin(const Config& config);
    bool change_channel(std::uint8_t channel);
    bool pending() const { return uxQueueMessagesWaiting(rx_queue_) > 0; }
    bool send_voice(const walkie::protocol::VoicePacket& packet);
    bool receive(RxPacket& packet, TickType_t timeout_ticks = 0);
    std::size_t drain();

    void set_receive_enabled(bool enabled);

    const Config& config() const {
        return config_;
    }

    const std::array<std::uint8_t, 6>& local_mac() const {
        return local_mac_;
    }

    const Stats& stats() const {
        return stats_;
    }

private:
    static constexpr std::size_t kRxQueueLength = 12;

    struct RawFrame {
        std::uint16_t frame_control;
        std::uint16_t duration;
        std::uint8_t addr1[6];
        std::uint8_t addr2[6];
        std::uint8_t addr3[6];
        std::uint16_t sequence_control;
        std::uint8_t payload[sizeof(walkie::protocol::VoicePacket)];
    } __attribute__((packed));

    using QueueItem = RxPacket;

    static void promiscuous_rx_cb(void* buf, wifi_promiscuous_pkt_type_t type);
    void handle_promiscuous_packet(const wifi_promiscuous_pkt_t* packet, wifi_promiscuous_pkt_type_t type);

    static WalkieRadio* instance_;
    inline static RawFrame s_tx_frame_{};
    inline static StaticQueue_t s_rx_queue_impl_{};
    inline static std::array<std::uint8_t, kRxQueueLength * sizeof(QueueItem)> s_rx_queue_storage_{};

    Config config_{};
    std::array<std::uint8_t, 6> local_mac_{};
    QueueHandle_t rx_queue_ = nullptr;
    volatile bool receive_enabled_ = true;
    Stats stats_{};
};
