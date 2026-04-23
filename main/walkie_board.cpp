#include "walkie_board.hpp"

#include "cardputer_adv_board.hpp"
#include "cores3se_board.hpp"
#include "sdkconfig.h"

WalkieBoard& walkie_board() {
#if CONFIG_WALKIE_BOARD_CARDPUTER_ADV
    static CardputerAdvBoard s_board;
    return s_board;
#elif CONFIG_WALKIE_BOARD_CORES3SE
    static CoreS3SeBoard s_board;
    return s_board;
#else
#error "Unsupported walkie board selection"
#endif
}
