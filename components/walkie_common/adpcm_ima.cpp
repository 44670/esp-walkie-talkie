#include "adpcm_ima.hpp"

#include <algorithm>
#include <cstdlib>

namespace {

constexpr int kIndexAdjustTable[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8,
};

constexpr int kStepTable[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};

int clamp_step_index_int(int value) {
    return std::clamp(value, 0, 88);
}

int clamp_predictor_int(int value) {
    return std::clamp(value, -32768, 32767);
}

int choose_initial_step_index(const std::int16_t* samples, std::size_t sample_count) {
    if (samples == nullptr || sample_count < 2) {
        return 0;
    }

    const std::size_t window = std::min<std::size_t>(sample_count - 1, 4);
    int average_delta = 0;
    for (std::size_t i = 1; i <= window; ++i) {
        average_delta += std::abs(static_cast<int>(samples[i]) - static_cast<int>(samples[i - 1]));
    }
    average_delta /= static_cast<int>(window);

    int best_index = 0;
    int best_error = std::abs(kStepTable[0] - average_delta);
    for (int i = 1; i < 89; ++i) {
        const int error = std::abs(kStepTable[i] - average_delta);
        if (error < best_error) {
            best_error = error;
            best_index = i;
        }
    }
    return best_index;
}

}  // namespace

namespace walkie::adpcm {

std::uint8_t clamp_step_index(int value) {
    return static_cast<std::uint8_t>(clamp_step_index_int(value));
}

std::int16_t clamp_predictor(int value) {
    return static_cast<std::int16_t>(clamp_predictor_int(value));
}

State make_initial_state(const std::int16_t* samples, std::size_t sample_count) {
    State state{};
    if (samples == nullptr || sample_count == 0) {
        return state;
    }

    state.predictor = samples[0];
    state.step_index = choose_initial_step_index(samples, sample_count);
    return state;
}

std::uint8_t encode_nibble(State& state, std::int16_t sample) {
    state.predictor = clamp_predictor_int(state.predictor);
    state.step_index = clamp_step_index_int(state.step_index);

    int delta = static_cast<int>(sample) - state.predictor;
    std::uint8_t code = 0;
    if (delta < 0) {
        code = 0x08;
        delta = -delta;
    }

    const int step = kStepTable[state.step_index];
    int diff = step >> 3;

    if (delta >= step) {
        code |= 0x04;
        delta -= step;
        diff += step;
    }
    if (delta >= (step >> 1)) {
        code |= 0x02;
        delta -= (step >> 1);
        diff += (step >> 1);
    }
    if (delta >= (step >> 2)) {
        code |= 0x01;
        diff += (step >> 2);
    }

    if ((code & 0x08) != 0) {
        state.predictor -= diff;
    } else {
        state.predictor += diff;
    }
    state.predictor = clamp_predictor_int(state.predictor);
    state.step_index = clamp_step_index_int(state.step_index + kIndexAdjustTable[code]);
    return code;
}

std::int16_t decode_nibble(State& state, std::uint8_t nibble) {
    nibble &= 0x0F;
    state.step_index = clamp_step_index_int(state.step_index);

    const int step = kStepTable[state.step_index];
    int diff = step >> 3;
    if ((nibble & 0x04) != 0) {
        diff += step;
    }
    if ((nibble & 0x02) != 0) {
        diff += (step >> 1);
    }
    if ((nibble & 0x01) != 0) {
        diff += (step >> 2);
    }

    if ((nibble & 0x08) != 0) {
        state.predictor -= diff;
    } else {
        state.predictor += diff;
    }
    state.predictor = clamp_predictor_int(state.predictor);
    state.step_index = clamp_step_index_int(state.step_index + kIndexAdjustTable[nibble]);
    return static_cast<std::int16_t>(state.predictor);
}

bool encode_block(const std::int16_t* samples, std::size_t sample_count, Block& block) {
    if (samples == nullptr || sample_count != kSamplesPerFrame) {
        return false;
    }

    block = {};
    State state = make_initial_state(samples, sample_count);
    block.header.predictor = static_cast<std::int16_t>(state.predictor);
    block.header.step_index = static_cast<std::uint8_t>(state.step_index);

    std::size_t out_index = 0;
    bool have_low_nibble = false;
    std::uint8_t packed = 0;

    for (std::size_t i = 1; i < sample_count; ++i) {
        const std::uint8_t code = encode_nibble(state, samples[i]);
        if (!have_low_nibble) {
            packed = code;
            have_low_nibble = true;
            continue;
        }

        packed |= static_cast<std::uint8_t>(code << 4);
        block.data[out_index++] = packed;
        packed = 0;
        have_low_nibble = false;
    }

    if (have_low_nibble) {
        block.data[out_index++] = packed;
    }

    return out_index == kEncodedBytes;
}

bool decode_block(const Block& block, std::int16_t* samples, std::size_t sample_count) {
    if (samples == nullptr || sample_count != kSamplesPerFrame) {
        return false;
    }
    if (block.header.step_index > 88) {
        return false;
    }

    State state{};
    state.predictor = block.header.predictor;
    state.step_index = block.header.step_index;

    samples[0] = static_cast<std::int16_t>(state.predictor);
    for (std::size_t i = 1; i < sample_count; ++i) {
        const std::size_t nibble_index = i - 1;
        const std::uint8_t packed = block.data[nibble_index / 2];
        const std::uint8_t code = (nibble_index & 1U) == 0 ? (packed & 0x0F) : (packed >> 4);
        samples[i] = decode_nibble(state, code);
    }
    return true;
}

}  // namespace walkie::adpcm
