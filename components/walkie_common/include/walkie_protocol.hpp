#pragma once

#include "adpcm_ima.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace walkie::protocol {

using Bssid = std::array<std::uint8_t, 6>;
constexpr Bssid kDefaultBssid{0x02, 0x57, 0x54, 0x54, 0x4B, 0x31};

// Nearby radios can decode frames from overlapping channels. Keep the original
// BSSID on channel 6 and give every other channel a distinct on-air identifier.
constexpr Bssid channel_bssid(Bssid base, std::uint8_t channel) {
    if (channel != 6) base.back() ^= channel;
    return base;
}

constexpr std::uint32_t kMagic = 0x314B5457u;
constexpr std::uint8_t kVersion = 2;
constexpr std::uint8_t kPacketTypeVoice = 1;
constexpr std::uint8_t kCodecImaAdpcm = 1;
constexpr std::uint16_t kSampleRateHz = 8000;
constexpr std::size_t kBlocksPerPacket = 5;
constexpr std::size_t kPacketSampleCount = adpcm::kSamplesPerFrame * kBlocksPerPacket;

#pragma pack(push, 1)
struct EncodedBlock {
    std::int16_t predictor = 0;
    std::uint8_t step_index = 0;
    std::uint8_t adpcm[adpcm::kEncodedBytes]{};
};

struct VoicePacket {
    std::uint32_t magic = kMagic;
    std::uint8_t version = kVersion;
    std::uint8_t packet_type = kPacketTypeVoice;
    std::uint16_t flags = 0;
    std::uint32_t sequence = 0;
    std::uint16_t sample_rate_hz = kSampleRateHz;
    std::uint16_t sample_count = 0;
    std::uint8_t block_count = 0;
    std::uint8_t codec = kCodecImaAdpcm;
    EncodedBlock blocks[kBlocksPerPacket]{};
};
#pragma pack(pop)

static_assert(sizeof(VoicePacket) == 433, "Voice packet size changed unexpectedly");

using WirePacket = std::array<std::uint8_t, sizeof(VoicePacket)>;

inline bool is_valid_voice_packet(const VoicePacket& packet) {
    if (packet.magic != kMagic ||
        packet.version != kVersion ||
        packet.packet_type != kPacketTypeVoice ||
        packet.codec != kCodecImaAdpcm ||
        packet.sample_rate_hz != kSampleRateHz ||
        packet.block_count == 0 ||
        packet.block_count > kBlocksPerPacket ||
        packet.sample_count != (packet.block_count * adpcm::kSamplesPerFrame)) {
        return false;
    }

    for (std::size_t i = 0; i < packet.block_count; ++i) {
        if (packet.blocks[i].step_index > 88) {
            return false;
        }
    }
    return true;
}

inline bool fill_voice_packet(
    VoicePacket& packet,
    std::uint32_t sequence,
    const adpcm::Block* blocks,
    std::size_t block_count) {
    if (blocks == nullptr || block_count == 0 || block_count > kBlocksPerPacket) {
        return false;
    }

    packet = {};
    packet.sequence = sequence;
    packet.sample_count = static_cast<std::uint16_t>(block_count * adpcm::kSamplesPerFrame);
    packet.block_count = static_cast<std::uint8_t>(block_count);
    for (std::size_t i = 0; i < block_count; ++i) {
        packet.blocks[i].predictor = blocks[i].header.predictor;
        packet.blocks[i].step_index = blocks[i].header.step_index;
        std::memcpy(packet.blocks[i].adpcm, blocks[i].data.data(), blocks[i].data.size());
    }
    return true;
}

inline bool extract_block(const VoicePacket& packet, std::size_t block_index, adpcm::Block& block) {
    if (block_index >= packet.block_count) {
        return false;
    }

    block = {};
    block.header.predictor = packet.blocks[block_index].predictor;
    block.header.step_index = packet.blocks[block_index].step_index;
    std::memcpy(block.data.data(), packet.blocks[block_index].adpcm, block.data.size());
    return true;
}

inline WirePacket serialize_voice_packet(const VoicePacket& packet) {
    WirePacket wire{};
    std::memcpy(wire.data(), &packet, sizeof(packet));
    return wire;
}

inline bool parse_voice_packet(const void* data, std::size_t len, VoicePacket& packet) {
    if (data == nullptr || len < sizeof(packet)) {
        return false;
    }
    std::memcpy(&packet, data, sizeof(packet));
    return is_valid_voice_packet(packet);
}

}  // namespace walkie::protocol
