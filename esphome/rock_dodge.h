#pragma once
// Rock Dodge: a tiny dodging game for the 4-digit ALPSTUGA display.
// The ship is the bottom segment (D) of one of the 4 digits and moves left/right.
// Rocks appear in the top segment (A) of a random digit, fall to the middle (G)
// and then land: on the ship it is game over, anywhere else it scores a point.
// The game gets faster as the score goes up.

#include <algorithm>

#include "esphome/core/helpers.h"

namespace rock_dodge {

static const uint8_t SEG_TOP = 0x01;     // A
static const uint8_t SEG_MIDDLE = 0x40;  // G
static const uint8_t SEG_BOTTOM = 0x08;  // D

enum State { WAITING, PLAYING, OVER };

struct Game {
  State state{WAITING};
  int ship{1};
  uint8_t row_top{0};     // bit n = rock in the top segment of digit n
  uint8_t row_middle{0};  // bit n = rock in the middle segment of digit n
  int score{0};
  uint32_t step_ms{700};
  uint32_t last_step{0};
  uint32_t over_at{0};

  void start(uint32_t now) {
    this->state = PLAYING;
    this->ship = 1;
    this->row_top = 0;
    this->row_middle = 0;
    this->score = 0;
    this->step_ms = 700;
    this->last_step = now;
  }

  // dir: -1 left, +1 right. While no game runs, any press starts one.
  void press(int dir, uint32_t now) {
    if (this->state == PLAYING) {
      this->ship = std::max(0, std::min(3, this->ship + dir));
      return;
    }
    if (this->state == OVER && now - this->over_at < 1500)
      return;  // don't restart by accident right after a crash
    this->start(now);
  }

  // Call often; returns true when the picture changed.
  bool tick(uint32_t now) {
    if (this->state == OVER && now - this->over_at > 8000) {
      this->state = WAITING;
      return true;
    }
    if (this->state != PLAYING || now - this->last_step < this->step_ms)
      return false;
    this->last_step = now;

    // Rocks in the middle row land.
    if (this->row_middle & (1 << this->ship)) {
      this->state = OVER;
      this->over_at = now;
      return true;
    }
    this->score += __builtin_popcount(this->row_middle);
    this->row_middle = this->row_top;
    this->row_top = 0;
    if (esphome::random_uint32() % 100 < 65)
      this->row_top = 1 << (esphome::random_uint32() % 4);
    this->step_ms = std::max<int>(200, 700 - this->score * 15);
    return true;
  }

  template<typename Display> void draw(Display &it, uint32_t now) {
    switch (this->state) {
      case WAITING:
        it.print("PLAY");
        break;
      case PLAYING:
        for (int col = 0; col < 4; col++) {
          uint8_t segments = 0;
          if (this->row_top & (1 << col))
            segments |= SEG_TOP;
          if (this->row_middle & (1 << col))
            segments |= SEG_MIDDLE;
          if (col == this->ship)
            segments |= SEG_BOTTOM;
          it.set_digit(col, segments);
        }
        break;
      case OVER:
        // Crash: the ship blinks for a moment, then the score shows.
        if (now - this->over_at < 1500) {
          if ((now / 150) % 2 == 0)
            it.set_digit(this->ship, SEG_BOTTOM | SEG_MIDDLE);
        } else {
          it.printf("%4d", std::min(this->score, 9999));
        }
        break;
    }
  }
};

inline Game game;

}  // namespace rock_dodge
