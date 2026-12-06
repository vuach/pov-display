#pragma once
#include <stdint.h>

namespace motor {
constexpr uint16_t idleUs = 1000;
constexpr uint16_t captureCapUs = 1240;
constexpr uint16_t maxUs = 1300;
constexpr uint32_t armMs = 5000;
constexpr uint32_t spinupMs = 12000;
constexpr uint32_t linkTimeoutMs = 1000;
constexpr uint32_t controlIntervalMs = 160;
static_assert(idleUs < captureCapUs && captureCapUs <= maxUs);

enum class State { waiting, spinup, running, stopped };

struct Reading {
  bool online, hall;
  uint32_t boot, turn, rawMilliHz, milliHz;
};

struct Controller {
  State state = State::waiting;
  uint16_t pulse = idleUs;
  uint32_t entered = 0, adjusted = 0, activeBoot = 0, lastTurn = 0;
  const char* reason = "";
  bool haveTurn = false;

  void stop(const char* why) {
    if (state == State::stopped) return;
    state = State::stopped;
    pulse = idleUs;
    reason = why;
  }

  void step(uint32_t now, const Reading& input, bool stopPressed) {
    if (stopPressed) stop("STOP");
    if (state == State::stopped) return;
    if (input.online && input.hall &&
        (input.rawMilliHz >= 22500 || input.milliHz >= 21200)) {
      stop("OVERSPEED");
      return;
    }
    if (state == State::waiting) {
      if (now - entered >= armMs && input.online && !input.hall) {
        state = State::spinup;
        entered = adjusted = now;
        activeBoot = input.boot;
      }
      return;
    }
    if (!input.online || input.boot != activeBoot) {
      stop("LINK_LOST");
      return;
    }
    if (state == State::spinup && input.hall && input.milliHz >= 10000) {
      state = State::running;
      adjusted = now;
    }
    if (state == State::running && !input.hall) {
      stop("HALL_LOST");
      return;
    }
    if (state == State::spinup && now - entered >= spinupMs) {
      stop("NO_TACH_AT_START");
      return;
    }
    if (now - adjusted < controlIntervalMs) return;

    if (state == State::spinup) {
      pulse = pulse + 5 < captureCapUs ? pulse + 5 : captureCapUs;
    } else {
      if (haveTurn && lastTurn == input.turn) return;
      haveTurn = true;
      lastTurn = input.turn;
      if (input.rawMilliHz >= 20000 || input.milliHz > 19300) {
        pulse = pulse > idleUs + 3 ? pulse - 3 : idleUs;
      } else if (input.milliHz < 18700 && input.rawMilliHz < 19300 && pulse < maxUs) {
        pulse += input.milliHz < 17000 && pulse + 2 <= maxUs ? 2 : 1;
      }
    }
    adjusted = now;
  }
};
}
