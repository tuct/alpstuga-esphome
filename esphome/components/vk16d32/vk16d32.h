#pragma once

#include <algorithm>
#include <functional>

#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"
#include "esphome/core/time.h"

namespace esphome {
namespace vk16d32 {

// Display positions, left to right: 0 = digit 1, 1 = digit 2, ':' / '.', 2 = digit 3,
// 3 = digit 4 (the bigger dot-matrix digit). Segments use bit0..6 = A..G.

// Icons: high byte = RAM register, low byte = bit mask.
enum Icon : uint16_t {
  ICON_DROPLET = 0x0080,      // 0x00 bit7 (LEDA)
  ICON_DOT = 0x0180,          // 0x01 bit7, decimal dot after digit 2 (LED2_H)
  ICON_THERMOMETER = 0x0280,  // 0x02 bit7 (LEDC)
  ICON_CO2 = 0x0661,          // 0x06 bits 0, 5, 6 (CO1-CO3)
  ICON_COLON = 0x0703,        // 0x07 bits 0, 1 (LED2_I, LED2_J)
  ICON_DIGIT4_DOTS = 0x07FC,  // 0x07 bits 2-7, inner dots of digit 4 (LED4_H/I)
  ICON_PM25 = 0x083D,         // 0x08 bits 0, 2-5 (PM1-PM5)
  ICON_AM = 0x0B03,           // 0x0B bits 0, 1: both AM LEDs
  ICON_PM = 0x0B0C,           // 0x0B bits 2, 3: both PM LEDs (bit 3 = LED_PMA, blue)
};

class VK16D32 : public PollingComponent, public i2c::I2CDevice {
 public:
  void set_writer(std::function<void(VK16D32 &)> &&writer) { this->writer_ = std::move(writer); }
  // Settings, written with every update (datasheet VK16D32 Rev 1.2):
  // 0x10 LED current per SEG: level 0-7 = 4.37 mA to 35 mA in 4.37 mA steps (chip default 7).
  void set_brightness(uint8_t level) { this->brightness_ = std::min<uint8_t>(level, 7); }
  uint8_t get_brightness() const { return this->brightness_; }
  // 0x11 number of scanned GRIDs, 1-12 (chip default 12).
  void set_grids(uint8_t grids) { this->grids_ = std::max<uint8_t>(1, std::min<uint8_t>(grids, 12)); }
  // 0x12 bit1 display on/off. bit0 (normal mode, 0 = shutdown) is always kept at 1.
  void set_display_on(bool on) { this->display_on_ = on; }
  bool is_display_on() const { return this->display_on_; }
  // Which of the three LED layers of digit 4 (0x03, 0x04, 0x05) a character lights:
  // bit0 = layer 1 ... bit2 = layer 3. Default all three.
  void set_digit4_layers(uint8_t mask) { this->digit4_layers_ = mask & 0x07; }

  void setup() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // Drawing, for the lambda: the buffer is cleared before every lambda call.
  // print() writes characters from position pos on and returns the next free position.
  // '.' after digit 2 lights the decimal dot, ':' after digit 2 the colon; "°" and '*'
  // draw a degree sign. The other positions have no dot: a '.' there is skipped.
  // '%' works on digit 4 only (drawn with its inner dots); elsewhere it is blank.
  // On digit 4, "°" and '*' are a small 2 x 2 dot degree sign, as IKEA draws it.
  uint8_t print(uint8_t pos, const char *str);
  uint8_t print(const char *str) { return this->print(0, str); }
  uint8_t printf(uint8_t pos, const char *format, ...) __attribute__((format(printf, 3, 4)));
  uint8_t printf(const char *format, ...) __attribute__((format(printf, 2, 3)));
  uint8_t strftime(uint8_t pos, const char *format, ESPTime time) __attribute__((format(strftime, 3, 0)));
  uint8_t strftime(const char *format, ESPTime time) __attribute__((format(strftime, 2, 0)));

  // Raw segments A..G (bit0..6) at a position; keeps the icon in bit7.
  void set_digit(uint8_t pos, uint8_t segments);
  // Digit 4 dot by dot: segments A..G of each LED layer (0x03, 0x04, 0x05) and the
  // 6 inner dots (bits 2-7 of 0x07, the colon bits stay). Digit 4 is a 5 x 9 dot
  // grid, each segment is 3 dots, one per layer (number = layer, i = inner dot):
  //      c0 c1 c2 c3 c4
  //   r0  .  A1 A2 A3 .
  //   r1 F3  i  .  .  B1
  //   r2 F2  i  .  .  B2
  //   r3 F1  .  .  i  B3
  //   r4  .  G1 G2 G3 .
  //   r5 E3  i  .  .  C1
  //   r6 E2  .  .  i  C2
  //   r7 E1  .  .  i  C3
  //   r8  .  D3 D2 D1 .
  // inner: mask for bits 2-7 of 0x07 (0xFC = all six inner dots).
  void set_digit4_dots(uint8_t layer1, uint8_t layer2, uint8_t layer3, uint8_t inner);
  void set_icon(Icon icon, bool on = true);
  // Any RAM bit, for LEDs without a name here. reg 0x00-0x0B (one byte per GRID,
  // bit0-7 = SEG1-8).
  void set_raw(uint8_t reg, uint8_t value);
  void set_bit(uint8_t reg, uint8_t bit, bool on = true);

  static uint8_t segments_for(char c);

  // Writes the buffer now; update() calls it after the lambda.
  void display();

 protected:
  std::function<void(VK16D32 &)> writer_;
  uint8_t buffer_[12]{};  // display RAM 0x00-0x0B
  uint8_t brightness_{4};
  uint8_t grids_{12};
  bool display_on_{true};
  uint8_t digit4_layers_{0x07};
  bool last_ok_{true};
};

}  // namespace vk16d32
}  // namespace esphome
