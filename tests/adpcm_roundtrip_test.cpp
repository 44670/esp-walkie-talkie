#include "adpcm_ima.hpp"
#include "walkie_protocol.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

void require(bool condition, const std::string& message) {
    if (!condition) {
        fail(message);
    }
}

double rms_error(const std::vector<std::int16_t>& lhs, const std::vector<std::int16_t>& rhs) {
    require(lhs.size() == rhs.size(), "rms_error input size mismatch");
    double accum = 0.0;
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        const double diff = static_cast<double>(lhs[i]) - static_cast<double>(rhs[i]);
        accum += diff * diff;
    }
    return std::sqrt(accum / static_cast<double>(lhs.size()));
}

int max_abs_error(const std::vector<std::int16_t>& lhs, const std::vector<std::int16_t>& rhs) {
    require(lhs.size() == rhs.size(), "max_abs_error input size mismatch");
    int peak = 0;
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        peak = std::max(peak, std::abs(static_cast<int>(lhs[i]) - static_cast<int>(rhs[i])));
    }
    return peak;
}

std::vector<std::int16_t> generate_sine(std::size_t blocks, double hz, double amplitude) {
    std::vector<std::int16_t> pcm(blocks * walkie::adpcm::kSamplesPerFrame);
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(walkie::protocol::kSampleRateHz);
        const double sample = std::sin(2.0 * kPi * hz * t) * amplitude;
        pcm[i] = static_cast<std::int16_t>(std::lround(sample));
    }
    return pcm;
}

std::vector<std::int16_t> generate_clipped_voice_like(std::size_t blocks) {
    std::vector<std::int16_t> pcm(blocks * walkie::adpcm::kSamplesPerFrame);
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(walkie::protocol::kSampleRateHz);
        double sample = 17000.0 * std::sin(2.0 * kPi * 240.0 * t);
        sample += 7000.0 * std::sin(2.0 * kPi * 520.0 * t);
        sample += 4000.0 * std::sin(2.0 * kPi * 880.0 * t);
        sample = std::clamp(sample, -12000.0, 12000.0);
        pcm[i] = static_cast<std::int16_t>(std::lround(sample));
    }
    return pcm;
}

std::vector<std::int16_t> roundtrip_packets(
    const std::vector<std::int16_t>& pcm,
    const std::vector<std::size_t>& dropped_packets = {}) {
    require(
        pcm.size() % walkie::adpcm::kSamplesPerFrame == 0,
        "pcm length must be a whole number of adpcm blocks");

    const std::size_t block_count = pcm.size() / walkie::adpcm::kSamplesPerFrame;
    std::vector<walkie::adpcm::Block> encoded_blocks(block_count);
    for (std::size_t block_index = 0; block_index < block_count; ++block_index) {
        require(
            walkie::adpcm::encode_block(
                pcm.data() + (block_index * walkie::adpcm::kSamplesPerFrame),
                walkie::adpcm::kSamplesPerFrame,
                encoded_blocks[block_index]),
            "encode_block failed");
    }

    std::vector<std::int16_t> decoded;
    decoded.reserve(block_count * walkie::adpcm::kSamplesPerFrame);

    std::size_t packet_index = 0;
    for (std::size_t block_index = 0; block_index < block_count;
         block_index += walkie::protocol::kBlocksPerPacket, ++packet_index) {
        const std::size_t packet_block_count =
            std::min<std::size_t>(walkie::protocol::kBlocksPerPacket, block_count - block_index);
        walkie::protocol::VoicePacket packet{};
        require(
            walkie::protocol::fill_voice_packet(
                packet,
                static_cast<std::uint32_t>(block_index),
                encoded_blocks.data() + block_index,
                packet_block_count),
            "fill_voice_packet failed");
        const auto wire = walkie::protocol::serialize_voice_packet(packet);

        if (std::find(dropped_packets.begin(), dropped_packets.end(), packet_index) != dropped_packets.end()) {
            continue;
        }

        walkie::protocol::VoicePacket parsed{};
        require(
            walkie::protocol::parse_voice_packet(wire.data(), wire.size(), parsed),
            "parse_voice_packet failed");
        require(parsed.sequence == block_index, "packet sequence mismatch");
        require(parsed.block_count == packet_block_count, "packet block count mismatch");

        for (std::size_t packet_block = 0; packet_block < parsed.block_count; ++packet_block) {
            walkie::adpcm::Block unpacked{};
            require(
                walkie::protocol::extract_block(parsed, packet_block, unpacked),
                "extract_block failed");

            std::array<std::int16_t, walkie::adpcm::kSamplesPerFrame> block_pcm{};
            require(
                walkie::adpcm::decode_block(unpacked, block_pcm.data(), block_pcm.size()),
                "decode_block failed");
            decoded.insert(decoded.end(), block_pcm.begin(), block_pcm.end());
        }
    }

    return decoded;
}

void test_partial_packet_metadata() {
    const auto pcm = generate_sine(3, 330.0, 6000.0);
    std::array<walkie::adpcm::Block, 3> blocks{};
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        require(
            walkie::adpcm::encode_block(
                pcm.data() + (i * walkie::adpcm::kSamplesPerFrame),
                walkie::adpcm::kSamplesPerFrame,
                blocks[i]),
            "partial packet encode failed");
    }

    walkie::protocol::VoicePacket packet{};
    require(walkie::protocol::fill_voice_packet(packet, 42, blocks.data(), blocks.size()), "partial fill failed");
    const auto wire = walkie::protocol::serialize_voice_packet(packet);

    walkie::protocol::VoicePacket parsed{};
    require(walkie::protocol::parse_voice_packet(wire.data(), wire.size(), parsed), "partial parse failed");
    require(parsed.sequence == 42, "partial packet sequence mismatch");
    require(parsed.block_count == blocks.size(), "partial packet block count mismatch");
    require(
        parsed.sample_count == (blocks.size() * walkie::adpcm::kSamplesPerFrame),
        "partial packet sample count mismatch");
    std::cout << "PASS: partial_packet_metadata\n";
}

void test_silence_round_trip() {
    std::vector<std::int16_t> pcm(walkie::adpcm::kSamplesPerFrame * 4, 0);
    const auto decoded = roundtrip_packets(pcm);
    require(decoded == pcm, "silence should round-trip exactly");
    std::cout << "PASS: silence_round_trip\n";
}

void test_sine_round_trip_quality() {
    const auto pcm = generate_sine(10, 440.0, 12000.0);
    const auto decoded = roundtrip_packets(pcm);
    const double rmse = rms_error(pcm, decoded);
    const int peak = max_abs_error(pcm, decoded);
    require(rmse < 1900.0, "sine rmse too high");
    require(peak < 7000, "sine peak error too high");
    std::cout << "PASS: sine_round_trip_quality rmse=" << rmse << " peak=" << peak << '\n';
}

void test_clipped_signal_round_trip() {
    const auto pcm = generate_clipped_voice_like(10);
    const auto decoded = roundtrip_packets(pcm);
    const double rmse = rms_error(pcm, decoded);
    const int peak = max_abs_error(pcm, decoded);
    require(rmse < 2100.0, "clipped voice rmse too high");
    require(peak < 23000, "clipped voice peak error too high");
    std::cout << "PASS: clipped_signal_round_trip rmse=" << rmse << " peak=" << peak << '\n';
}

void test_lost_middle_block_does_not_corrupt_following_block() {
    const auto pcm = generate_sine(12, 523.25, 10000.0);

    walkie::adpcm::Block reference_block{};
    require(
        walkie::adpcm::encode_block(
            pcm.data() + (10 * walkie::adpcm::kSamplesPerFrame),
            walkie::adpcm::kSamplesPerFrame,
            reference_block),
        "reference encode failed");

    walkie::protocol::VoicePacket packet{};
    require(walkie::protocol::fill_voice_packet(packet, 10, &reference_block, 1), "reference fill failed");
    auto wire = walkie::protocol::serialize_voice_packet(packet);
    walkie::protocol::VoicePacket parsed{};
    require(walkie::protocol::parse_voice_packet(wire.data(), wire.size(), parsed), "reference parse failed");

    walkie::adpcm::Block unpacked{};
    require(walkie::protocol::extract_block(parsed, 0, unpacked), "reference extract failed");
    std::array<std::int16_t, walkie::adpcm::kSamplesPerFrame> expected{};
    require(walkie::adpcm::decode_block(unpacked, expected.data(), expected.size()), "reference decode failed");

    const auto after_drop = roundtrip_packets(pcm, {1});
    require(
        after_drop.size() == walkie::adpcm::kSamplesPerFrame * 7,
        "unexpected output size after packet drop");

    const auto recovered_begin =
        after_drop.begin() + static_cast<std::ptrdiff_t>(5 * walkie::adpcm::kSamplesPerFrame);
    require(
        std::equal(expected.begin(), expected.end(), recovered_begin),
        "following packet changed after packet loss");
    std::cout << "PASS: lost_middle_packet_does_not_corrupt_following_packet\n";
}

void test_packet_loop_end_to_end() {
    const auto pcm = generate_clipped_voice_like(12);
    const auto decoded = roundtrip_packets(pcm);
    require(decoded.size() == pcm.size(), "decoded size mismatch");
    const double rmse = rms_error(pcm, decoded);
    require(rmse < 2200.0, "end-to-end rmse too high");
    std::cout << "PASS: packet_loop_end_to_end rmse=" << rmse << '\n';
}

}  // namespace

int main() {
    test_partial_packet_metadata();
    test_silence_round_trip();
    test_sine_round_trip_quality();
    test_clipped_signal_round_trip();
    test_lost_middle_block_does_not_corrupt_following_block();
    test_packet_loop_end_to_end();
    std::cout << "ALL TESTS PASSED\n";
    return 0;
}
