#pragma once

// The 8042 PS/2 controller, shared by the keyboard (port 1, ROADMAP 3.1) and the
// mouse (port 2, ROADMAP 6.6) drivers. Private to drivers/ps2/. Every wait is a
// bounded poll of the status register, so a missing or stuck controller makes a
// call fail instead of hanging. Normal kernel code with interrupts off (driver
// initialization): the interrupt handlers only read the status and data ports.

#include <stdint.h>

namespace valk::drivers::ps2::i8042 {

// Data at 0x60; status (read) and commands (write) at 0x64.
inline constexpr uint16_t kDataPort = 0x60;
inline constexpr uint16_t kStatusPort = 0x64;
inline constexpr uint16_t kCommandPort = 0x64;

inline constexpr uint8_t kStatusOutputFull = 0x01;  // a byte waits at kDataPort
inline constexpr uint8_t kStatusInputFull = 0x02;   // the controller has not taken the last write
inline constexpr uint8_t kStatusAuxData = 0x20;     // the waiting byte is from port 2

inline constexpr uint8_t kCommandReadConfig = 0x20;
inline constexpr uint8_t kCommandWriteConfig = 0x60;
inline constexpr uint8_t kCommandDisablePort2 = 0xA7;
inline constexpr uint8_t kCommandEnablePort2 = 0xA8;
inline constexpr uint8_t kCommandTestPort2 = 0xA9;
inline constexpr uint8_t kCommandSelfTest = 0xAA;
inline constexpr uint8_t kCommandTestPort1 = 0xAB;
inline constexpr uint8_t kCommandDisablePort1 = 0xAD;
inline constexpr uint8_t kCommandEnablePort1 = 0xAE;
inline constexpr uint8_t kCommandWritePort2 = 0xD4;  // the next data byte goes to port 2

inline constexpr uint8_t kSelfTestPassed = 0x55;
inline constexpr uint8_t kPortTestPassed = 0x00;

// The controller configuration byte.
inline constexpr uint8_t kConfigPort1Interrupt = 0x01;
inline constexpr uint8_t kConfigPort2Interrupt = 0x02;
inline constexpr uint8_t kConfigPort1ClockOff = 0x10;
inline constexpr uint8_t kConfigPort2ClockOff = 0x20;
inline constexpr uint8_t kConfigTranslation = 0x40;  // set 2 from the keyboard becomes set 1

// Replies of PS/2 devices to their commands.
inline constexpr uint8_t kDeviceAck = 0xFA;
inline constexpr uint8_t kDeviceResend = 0xFE;

// Status reads before a wait gives up: about 0.1 s on real hardware.
inline constexpr uint32_t kMaxPolls = 100000;

[[nodiscard]] bool wait_until_writable();
[[nodiscard]] bool wait_until_readable();

[[nodiscard]] bool send_command(uint8_t command);
[[nodiscard]] bool write_data(uint8_t value);
// The next byte from either port.
[[nodiscard]] bool read_data(uint8_t& value);
// The next byte from port 2; bytes from port 1 that arrive first are dropped.
[[nodiscard]] bool read_port2_data(uint8_t& value);

[[nodiscard]] bool read_config(uint8_t& config);
[[nodiscard]] bool write_config(uint8_t config);

// Reads and drops what waits in the output buffer (a bounded number of bytes).
void drain_output();

}  // namespace valk::drivers::ps2::i8042
