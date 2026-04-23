#include "audio_backend.hpp"

#include "cardputer_adv_audio_backend.hpp"
#include "cores3se_audio_backend.hpp"
#include "sdkconfig.h"

WalkieAudioBackend& walkie_audio_backend() {
#if CONFIG_WALKIE_BOARD_CARDPUTER_ADV
    static CardputerAdvAudioBackend s_backend;
    return s_backend;
#elif CONFIG_WALKIE_BOARD_CORES3SE
    static CoreS3SeAudioBackend s_backend;
    return s_backend;
#else
#error "Unsupported walkie board selection"
#endif
}
