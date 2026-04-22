#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace walkie::adpcm {

constexpr std::size_t kSamplesPerFrame = 160;
constexpr std::size_t kEncodedNibbleCount = kSamplesPerFrame - 1;
constexpr std::size_t kEncodedBytes = (kEncodedNibbleCount + 1) / 2;

struct BlockHeader {
    std::int16_t predictor = 0;
    std::uint8_t step_index = 0;
    std::uint8_t reserved = 0;
};

struct Block {
    BlockHeader header{};
    std::array<std::uint8_t, kEncodedBytes> data{};
};

struct State {
    int predictor = 0;
    int step_index = 0;
};

std::uint8_t clamp_step_index(int value);
std::int16_t clamp_predictor(int value);
State make_initial_state(const std::int16_t* samples, std::size_t sample_count);
std::uint8_t encode_nibble(State& state, std::int16_t sample);
std::int16_t decode_nibble(State& state, std::uint8_t nibble);
bool encode_block(const std::int16_t* samples, std::size_t sample_count, Block& block);
bool decode_block(const Block& block, std::int16_t* samples, std::size_t sample_count);

}  // namespace walkie::adpcm
