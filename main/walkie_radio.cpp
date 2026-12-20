#include "walkie_radio.hpp"

#include <cstring>

#include <esp_check.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <nvs_flash.h>

namespace {

constexpr const char* kTag = "walkie_radio";
constexpr std::uint16_t kFrameControl = 0x0008;
constexpr std::size_t kDot11HeaderSize = 24;
constexpr std::size_t kFcsSize = 4;
constexpr std::int8_t kMaxWifiTxPowerQuarterDbm = 84;

bool is_broadcast_mac(const std::uint8_t* mac) {
    return mac[0] == 0xFF && mac[1] == 0xFF && mac[2] == 0xFF &&
           mac[3] == 0xFF && mac[4] == 0xFF && mac[5] == 0xFF;
}

bool mac_equal(const std::uint8_t* lhs, const std::uint8_t* rhs) {
    return std::memcmp(lhs, rhs, 6) == 0;
}

bool init_nvs_once() {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "nvs_flash_init failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

bool check_ok(esp_err_t err, const char* message) {
    if (err == ESP_OK) {
        return true;
    }
    ESP_LOGE(kTag, "%s: %s", message, esp_err_to_name(err));
    return false;
}

}  // namespace

WalkieRadio* WalkieRadio::instance_ = nullptr;

bool WalkieRadio::begin() {
    return begin(Config{});
}

bool WalkieRadio::begin(const Config& config) {
    config_ = config;
    stats_ = {};
    receive_enabled_ = true;

    rx_queue_ = xQueueCreateStatic(
        kRxQueueLength,
        sizeof(QueueItem),
        s_rx_queue_storage_.data(),
        &s_rx_queue_impl_);
    if (rx_queue_ == nullptr) {
        ESP_LOGE(kTag, "failed to create rx queue");
        return false;
    }

    if (!init_nvs_once()) {
        return false;
    }
    if (!check_ok(esp_netif_init(), "esp_netif_init failed")) {
        return false;
    }

    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(kTag, "esp_event_loop_create_default failed: %s", esp_err_to_name(err));
        return false;
    }

    static esp_netif_t* s_wifi_netif = nullptr;
    if (s_wifi_netif == nullptr) {
        s_wifi_netif = esp_netif_create_default_wifi_sta();
        if (s_wifi_netif == nullptr) {
            ESP_LOGE(kTag, "esp_netif_create_default_wifi_sta failed");
            return false;
        }
    }

    const wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (!check_ok(esp_wifi_init(&init_cfg), "esp_wifi_init failed")) {
        return false;
    }
    if (!check_ok(esp_wifi_set_storage(WIFI_STORAGE_RAM), "esp_wifi_set_storage failed")) {
        return false;
    }
    if (!check_ok(esp_wifi_set_mode(WIFI_MODE_STA), "esp_wifi_set_mode failed")) {
        return false;
    }
    if (!check_ok(esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_LR), "esp_wifi_set_protocol failed")) {
        return false;
    }

    const esp_err_t tx_rate_err = esp_wifi_config_80211_tx_rate(WIFI_IF_STA, WIFI_PHY_RATE_LORA_250K);
    if (tx_rate_err != ESP_OK) {
        ESP_LOGW(
            kTag,
            "esp_wifi_config_80211_tx_rate(LR250K) failed: %s; continuing with LR protocol only",
            esp_err_to_name(tx_rate_err));
    }

    if (!check_ok(esp_wifi_start(), "esp_wifi_start failed")) {
        return false;
    }
    if (!check_ok(
            esp_wifi_set_max_tx_power(kMaxWifiTxPowerQuarterDbm),
            "esp_wifi_set_max_tx_power failed")) {
        return false;
    }
    if (!check_ok(esp_wifi_set_ps(WIFI_PS_NONE), "esp_wifi_set_ps failed")) {
        return false;
    }
    if (!check_ok(esp_wifi_set_channel(config_.channel, WIFI_SECOND_CHAN_NONE), "esp_wifi_set_channel failed")) {
        return false;
    }
    if (!check_ok(esp_wifi_get_mac(WIFI_IF_STA, local_mac_.data()), "esp_wifi_get_mac failed")) {
        return false;
    }

    wifi_promiscuous_filter_t filter{};
    filter.filter_mask = WIFI_PROMIS_FILTER_MASK_DATA;
    if (!check_ok(esp_wifi_set_promiscuous_filter(&filter), "esp_wifi_set_promiscuous_filter failed")) {
        return false;
    }

    instance_ = this;
    if (!check_ok(esp_wifi_set_promiscuous_rx_cb(&WalkieRadio::promiscuous_rx_cb), "esp_wifi_set_promiscuous_rx_cb failed")) {
        return false;
    }
    if (!check_ok(esp_wifi_set_promiscuous(true), "esp_wifi_set_promiscuous failed")) {
        return false;
    }

    std::int8_t actual_tx_power = 0;
    if (!check_ok(esp_wifi_get_max_tx_power(&actual_tx_power), "esp_wifi_get_max_tx_power failed")) {
        return false;
    }

    ESP_LOGI(
        kTag,
        "started raw LR250 link on channel %u, tx power %.1f dBm, local mac %02X:%02X:%02X:%02X:%02X:%02X",
        config_.channel,
        static_cast<float>(actual_tx_power) * 0.25f,
        local_mac_[0], local_mac_[1], local_mac_[2],
        local_mac_[3], local_mac_[4], local_mac_[5]);
    return true;
}

bool WalkieRadio::change_channel(std::uint8_t channel) {
    if (channel == config_.channel) return true;
    set_receive_enabled(false);
    const auto result = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
    if (result == ESP_OK) config_.channel = channel;
    set_receive_enabled(true);
    ESP_LOGI(kTag, "channel %u", config_.channel);
    return check_ok(result, "retune failed");
}

bool WalkieRadio::send_voice(const walkie::protocol::VoicePacket& packet) {
    s_tx_frame_ = {};
    s_tx_frame_.frame_control = kFrameControl;
    s_tx_frame_.duration = 0;
    std::memcpy(s_tx_frame_.addr1, config_.destination.data(), sizeof(s_tx_frame_.addr1));
    std::memcpy(s_tx_frame_.addr2, local_mac_.data(), sizeof(s_tx_frame_.addr2));
    std::memcpy(s_tx_frame_.addr3, config_.channel_bssid().data(), sizeof(s_tx_frame_.addr3));
    s_tx_frame_.sequence_control = 0;
    const auto wire = walkie::protocol::serialize_voice_packet(packet);
    std::memcpy(s_tx_frame_.payload, wire.data(), wire.size());

    const esp_err_t err = esp_wifi_80211_tx(WIFI_IF_STA, &s_tx_frame_, sizeof(s_tx_frame_), true);
    if (err != ESP_OK) {
        ++stats_.tx_fail;
        return false;
    }
    ++stats_.tx_sent;
    return true;
}

bool WalkieRadio::receive(RxPacket& packet, TickType_t timeout_ticks) {
    return xQueueReceive(rx_queue_, &packet, timeout_ticks) == pdTRUE;
}

std::size_t WalkieRadio::drain() {
    QueueItem item{};
    std::size_t count = 0;
    while (xQueueReceive(rx_queue_, &item, 0) == pdTRUE) {
        ++count;
    }
    return count;
}

void WalkieRadio::set_receive_enabled(bool enabled) {
    receive_enabled_ = enabled;
    if (!enabled) {
        drain();
    }
}

void WalkieRadio::promiscuous_rx_cb(void* buf, wifi_promiscuous_pkt_type_t type) {
    if (instance_ == nullptr || buf == nullptr) {
        return;
    }
    instance_->handle_promiscuous_packet(static_cast<const wifi_promiscuous_pkt_t*>(buf), type);
}

void WalkieRadio::handle_promiscuous_packet(const wifi_promiscuous_pkt_t* packet, wifi_promiscuous_pkt_type_t type) {
    if (!receive_enabled_ || packet == nullptr || type != WIFI_PKT_DATA || packet->rx_ctrl.rx_state != 0) {
        return;
    }

    if (packet->rx_ctrl.sig_len < (kDot11HeaderSize + sizeof(walkie::protocol::VoicePacket) + kFcsSize)) {
        return;
    }

    const std::size_t frame_len = packet->rx_ctrl.sig_len - kFcsSize;
    if (frame_len != sizeof(RawFrame)) {
        return;
    }

    const auto* frame = packet->payload;
    if (frame[0] != 0x08 || frame[1] != 0x00) {
        return;
    }
    if (!mac_equal(frame + 16, config_.channel_bssid().data())) {
        return;
    }
    if (mac_equal(frame + 10, local_mac_.data())) {
        return;
    }
    if (!is_broadcast_mac(frame + 4) && !mac_equal(frame + 4, local_mac_.data())) {
        return;
    }

    QueueItem item{};
    if (!walkie::protocol::parse_voice_packet(frame + kDot11HeaderSize, frame_len - kDot11HeaderSize, item.packet)) {
        ++stats_.rx_invalid;
        return;
    }

    std::memcpy(item.sender.data(), frame + 10, item.sender.size());
    item.rssi = packet->rx_ctrl.rssi;
    item.timestamp_us = packet->rx_ctrl.timestamp;
    if (xQueueSend(rx_queue_, &item, 0) != pdTRUE) {
        ++stats_.rx_dropped;
        return;
    }

    ++stats_.rx_received;
}
