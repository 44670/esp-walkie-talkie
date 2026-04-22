#pragma once

#include "adpcm_ima.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace walkie::protocol {

constexpr std::uint32_t kMagic = 0x314B5457u;
constexpr std::uint8_t kVersion = 1;
constexpr std::uint8_t kPacketTypeVoice = 1;
constexpr std::uint8_t kCodecImaAdpcm = 1;
constexpr std::uint16_t kSampleRateHz = 8000;

#pragma pack(push, 1)
struct VoicePacket {
    std::uint32_t magic = kMagic;
    std::uint8_t version = kVersion;
    std::uint8_t packet_type = kPacketTypeVoice;
    std::uint16_t flags = 0;
    std::uint32_t sequence = 0;
    std::uint16_t sample_rate_hz = kSampleRateHz;
    std::uint16_t sample_count = static_cast<std::uint16_t>(adpcm::kSamplesPerFrame);
    std::int16_t predictor = 0;
    std::uint8_t step_index = 0;
    std::uint8_t codec = kCodecImaAdpcm;
    std::uint8_t adpcm[adpcm::kEncodedBytes]{};
};
#pragma pack(pop)

static_assert(sizeof(VoicePacket) == 100, "Voice packet size changed unexpectedly");

using WirePacket = std::array<std::uint8_t, sizeof(VoicePacket)>;

inline bool is_valid_voice_packet(const VoicePacket& packet) {
    return packet.magic == kMagic &&
           packet.version == kVersion &&
           packet.packet_type == kPacketTypeVoice &&
           packet.codec == kCodecImaAdpcm &&
           packet.sample_rate_hz == kSampleRateHz &&
           packet.sample_count == adpcm::kSamplesPerFrame &&
           packet.step_index <= 88;
}

inline void fill_voice_packet(VoicePacket& packet, std::uint32_t sequence, const adpcm::Block& block) {
    packet = {};
    packet.sequence = sequence;
    packet.predictor = block.header.predictor;
    packet.step_index = block.header.step_index;
    std::memcpy(packet.adpcm, block.data.data(), block.data.size());
}

inline void extract_block(const VoicePacket& packet, adpcm::Block& block) {
    block = {};
    block.header.predictor = packet.predictor;
    block.header.step_index = packet.step_index;
    std::memcpy(block.data.data(), packet.adpcm, block.data.size());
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
