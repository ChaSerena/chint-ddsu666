#pragma once

// Arduino IDE: select your actual ESP32-S3 board. No third-party libraries needed.
constexpr char WIFI_SSID[] = "CHANGE_ME";
constexpr char WIFI_PASSWORD[] = "CHANGE_ME";
constexpr char WEB_USER[] = "admin";
constexpr char WEB_PASSWORD[] = "CHANGE_ME_TO_A_LONG_PASSWORD";

// GPIO examples only: verify against your board schematic.
constexpr int RS485_RX = 18;
constexpr int RS485_TX = 17;
constexpr int RS485_DE = 16; // DE and /RE tied together; -1 for automatic direction
constexpr unsigned INITIAL_BAUD = 9600;
constexpr uint8_t INITIAL_ADDRESS = 3; // User's actual LCD shows addr003.
constexpr uint32_t SERIAL_FORMAT = SERIAL_8N1;

// Reference map: CHINT ZTY0.464.1224 / ZTY0.464.1413 ONLY.
// Matching readouts alone do not prove that write registers match.
// Set true only after confirming the write map for your physical meter.
constexpr bool METER_WRITES_ENABLED = false;
// Keep 1 for direct-connected reference meter. CT versions require verified ratios.
constexpr float VOLTAGE_RATIO = 1.0f;
constexpr float CURRENT_RATIO = 1.0f;
// Set independently after verifying whether energy registers are primary/secondary.
constexpr float ENERGY_RATIO = 1.0f;
constexpr bool SWAP_FLOAT_WORDS = false;
