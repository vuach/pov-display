#pragma once
#include <stdint.h>
#include <stddef.h>
#include "wifi_config.h"

namespace pov {
constexpr char ssid[] = "POV-19";
constexpr char password[] = POV_WIFI_PASSWORD;
static_assert(sizeof(password) >= 9 && sizeof(password) <= 64, "Set a Wi-Fi password of 8 to 63 characters in wifi_config.h");
constexpr uint8_t channel = 1;
constexpr int8_t txPowerQuarterDbm = 34;
constexpr uint16_t statorPort = 4210;
constexpr uint16_t rotorPort = 4211;
constexpr uint8_t rotorHost = 250;
constexpr uint32_t protocol = 0x504f5601;
constexpr uint8_t radarScene = 8;
constexpr uint8_t textScene = 10;
constexpr uint8_t lastScene = textScene;
constexpr size_t radarTextBytes = 64;

struct Telemetry {
  uint32_t version, boot, packet, turn, periodUs, medianUs, activeScene;
};
struct Command {
  uint32_t version, boot, packet, scene, localClockSeconds;
};
struct RadarCommand {
  Command command;
  char text[radarTextBytes + 1];
  uint8_t reserved[3];
};
static_assert(sizeof(Telemetry) == 28 && sizeof(Command) == 20 && sizeof(RadarCommand) == 88,
              "Packet layout");
}
