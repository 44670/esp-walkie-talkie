#pragma once

#include <cstdint>

#include <driver/gpio.h>

namespace cores3se::hw {

constexpr std::uint32_t kI2cSpeedHz = 400000;

constexpr gpio_num_t kPinI2cScl = GPIO_NUM_11;
constexpr gpio_num_t kPinI2cSda = GPIO_NUM_12;

constexpr gpio_num_t kPinLcdSclk = GPIO_NUM_36;
constexpr gpio_num_t kPinLcdMosi = GPIO_NUM_37;
constexpr gpio_num_t kPinLcdDc = GPIO_NUM_35;
constexpr gpio_num_t kPinLcdCs = GPIO_NUM_3;

constexpr gpio_num_t kPinTouchInt = GPIO_NUM_21;

constexpr gpio_num_t kPinI2sMck = GPIO_NUM_0;
constexpr gpio_num_t kPinI2sBck = GPIO_NUM_34;
constexpr gpio_num_t kPinI2sWs = GPIO_NUM_33;
constexpr gpio_num_t kPinI2sDataOut = GPIO_NUM_13;
constexpr gpio_num_t kPinI2sDataIn = GPIO_NUM_14;

constexpr std::uint8_t kAw9523Addr = 0x58;
constexpr std::uint8_t kAw9523RegInput0 = 0x00;
constexpr std::uint8_t kAw9523RegInput1 = 0x01;
constexpr std::uint8_t kAw9523RegOutput0 = 0x02;
constexpr std::uint8_t kAw9523RegOutput1 = 0x03;
constexpr std::uint8_t kAw9523RegConfig0 = 0x04;
constexpr std::uint8_t kAw9523RegConfig1 = 0x05;
constexpr std::uint8_t kAw9523RegId = 0x10;
constexpr std::uint8_t kAw9523RegGlobalControl = 0x11;
constexpr std::uint8_t kAw9523RegLedMode0 = 0x12;
constexpr std::uint8_t kAw9523RegLedMode1 = 0x13;
constexpr std::uint8_t kAw9523ExpectedId = 0x23;

constexpr std::uint8_t kAw9523BusEnableMask = 0b00000010;
constexpr std::uint8_t kAw9523SpeakerEnableMask = 0b00000100;
constexpr std::uint8_t kAw9523UsbEnableMask = 0b00100000;
constexpr std::uint8_t kAw9523LcdResetMask = 0b00100000;
constexpr std::uint8_t kAw9523BoostEnableMask = 0b10000000;

constexpr std::uint8_t kAxp2101Addr = 0x34;
constexpr std::uint8_t kEs7210Addr = 0x40;
constexpr std::uint8_t kAw88298Addr = 0x36;
constexpr std::uint8_t kTouchAddr = 0x38;

}  // namespace cores3se::hw
