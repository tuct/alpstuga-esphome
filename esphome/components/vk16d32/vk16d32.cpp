#include "vk16d32.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome {
namespace vk16d32 {

static const char *const TAG = "vk16d32";

// Registers, from the datasheet (VK16D32 Rev 1.2, szvinka.com).
static const uint8_t REG_RAM = 0x00;         // 0x00-0x0B, one byte per GRID, bit0-7 = SEG1-8
static const uint8_t REG_BRIGHTNESS = 0x10;  // LED current level 0-7; 0x11 (GRID count - 1) follows
static const uint8_t REG_STATE = 0x12;       // bit0 normal mode (0 = shutdown), bit1 display on
static const uint8_t STATE_NORMAL = 0x01;
static const uint8_t STATE_DISPLAY_ON = 0x02;
static const uint8_t SEG_DEGREE = 0x63;  // A B F G
// The two inner dots at the top left of digit 4 (0x07). Guess: H1, H2 = bits 2, 3,
// from the labels H1-H3 / I1-I3, not seen lit one by one yet.
static const uint8_t DIGIT4_INNER_TOP_LEFT = 0x0C;

// Segment bits: A=0x01 B=0x02 C=0x04 D=0x08 E=0x10 F=0x20 G=0x40.
static const uint8_t DIGITS[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
static const uint8_t LETTERS[26] = {
    0x77, 0x7C, 0x39, 0x5E, 0x79, 0x71, 0x3D, 0x76, 0x30, 0x1E, 0x76, 0x38, 0x37,  // A-M
    0x54, 0x3F, 0x73, 0x67, 0x50, 0x6D, 0x78, 0x3E, 0x3E, 0x3E, 0x76, 0x6E, 0x5B,  // N-Z
};

uint8_t VK16D32::segments_for(char c) {
  if (c >= '0' && c <= '9')
    return DIGITS[c - '0'];
  switch (c) {
    // Lowercase forms that read better than the uppercase ones.
    case 'c':
      return 0x58;
    case 'h':
      return 0x74;
    case 'i':
      return 0x04;
    case 'o':
      return 0x5C;
    case 'u':
      return 0x1C;
    case '-':
      return 0x40;
    case '_':
      return 0x08;
    case '=':
      return 0x48;
    case '"':
      return 0x22;
    case '\'':
      return 0x20;
    case '[':
      return 0x39;
    case ']':
      return 0x0F;
    case '?':
      return 0x53;
    case '/':
      return 0x52;
    case '*':
      return SEG_DEGREE;
    default:
      break;
  }
  if (c >= 'a' && c <= 'z')
    return LETTERS[c - 'a'];
  if (c >= 'A' && c <= 'Z')
    return LETTERS[c - 'A'];
  return 0x00;
}

void VK16D32::setup() {
  memset(this->buffer_, 0, sizeof(this->buffer_));
  this->display();
}

void VK16D32::dump_config() {
  ESP_LOGCONFIG(TAG, "VK16D32:");
  LOG_I2C_DEVICE(this);
  ESP_LOGCONFIG(TAG, "  Brightness: %u (%.1f mA)", this->brightness_, (this->brightness_ + 1) * 4.375f);
  ESP_LOGCONFIG(TAG, "  GRIDs: %u", this->grids_);
  LOG_UPDATE_INTERVAL(this);
}

void VK16D32::update() {
  memset(this->buffer_, 0, sizeof(this->buffer_));
  if (this->writer_)
    this->writer_(*this);
  this->display();
}

void VK16D32::display() {
  // Datasheet order: state first (after power-up the chip is in shutdown and ignores
  // everything else until bit0 is set), then display RAM, then current and GRID count.
  // The chip is never put into shutdown: "off" only clears the display-on bit.
  uint8_t state = STATE_NORMAL | (this->display_on_ ? STATE_DISPLAY_ON : 0);
  i2c::ErrorCode err = this->write_register(REG_STATE, &state, 1);
  if (err == i2c::ERROR_OK)
    err = this->write_register(REG_RAM, this->buffer_, sizeof(this->buffer_));
  if (err == i2c::ERROR_OK) {
    uint8_t settings[2] = {this->brightness_, (uint8_t) (this->grids_ - 1)};
    err = this->write_register(REG_BRIGHTNESS, settings, sizeof(settings));
  }
  bool ok = err == i2c::ERROR_OK;
  if (ok != this->last_ok_) {
    if (ok) {
      ESP_LOGI(TAG, "Display answers again");
    } else {
      ESP_LOGW(TAG, "Display does not answer (I2C error %d): is the ALPSTUGA powered?", (int) err);
    }
    this->last_ok_ = ok;
  }
  if (ok) {
    this->status_clear_warning();
  } else {
    this->status_set_warning();
  }
}

void VK16D32::set_digit(uint8_t pos, uint8_t segments) {
  segments &= 0x7F;
  if (pos < 3) {
    // bit7 of digits 1-3 is an icon (droplet, dot, thermometer): keep it.
    this->buffer_[pos] = (this->buffer_[pos] & 0x80) | segments;
  } else if (pos == 3) {
    for (uint8_t layer = 0; layer < 3; layer++) {
      if (this->digit4_layers_ & (1 << layer))
        this->buffer_[3 + layer] = segments;
    }
  }
}

void VK16D32::set_digit4_dots(uint8_t layer1, uint8_t layer2, uint8_t layer3, uint8_t inner) {
  this->buffer_[0x03] = layer1 & 0x7F;
  this->buffer_[0x04] = layer2 & 0x7F;
  this->buffer_[0x05] = layer3 & 0x7F;
  this->buffer_[0x07] = (this->buffer_[0x07] & 0x03) | (inner & 0xFC);
}

void VK16D32::set_icon(Icon icon, bool on) {
  uint8_t reg = (icon >> 8) & 0x0F;
  uint8_t mask = icon & 0xFF;
  if (on) {
    this->buffer_[reg] |= mask;
  } else {
    this->buffer_[reg] &= ~mask;
  }
}

void VK16D32::set_raw(uint8_t reg, uint8_t value) {
  if (reg < sizeof(this->buffer_))
    this->buffer_[reg] = value;
}

void VK16D32::set_bit(uint8_t reg, uint8_t bit, bool on) {
  if (reg >= sizeof(this->buffer_) || bit > 7)
    return;
  if (on) {
    this->buffer_[reg] |= 1 << bit;
  } else {
    this->buffer_[reg] &= ~(1 << bit);
  }
}

uint8_t VK16D32::print(uint8_t pos, const char *str) {
  for (const char *p = str; *p != '\0' && pos < 4; p++) {
    char c = *p;
    if (c == '.' || c == ':') {
      // Only the gap after digit 2 has a dot and a colon.
      if (pos == 2)
        this->set_icon(c == '.' ? ICON_DOT : ICON_COLON);
      continue;
    }
    if (c == '%') {
      if (pos == 3) {
        // Top-left block F3 F2 + 2 inner dots, straight diagonal B2 i G2 i E2,
        // bottom-right block 2 inner dots + C2 C3 (see the grid in vk16d32.h).
        this->set_digit4_dots(0x00, 0x76 /* B C E F G */, 0x24 /* C F */, 0xFC);
      }
      pos++;
      continue;
    }
    bool degree = c == '*';
    if ((uint8_t) c == 0xC2 && (uint8_t) p[1] == 0xB0) {  // UTF-8 "°"
      degree = true;
      p++;
    }
    if (degree && pos == 3) {
      // 2 x 2 block top left: F3 F2 and the two inner dots beside them.
      this->set_digit4_dots(0x00, 0x20 /* F */, 0x20 /* F */, DIGIT4_INNER_TOP_LEFT);
      pos++;
      continue;
    }
    uint8_t segments;
    if (degree) {
      segments = SEG_DEGREE;
    } else {
      segments = segments_for(c);
    }
    this->set_digit(pos++, segments);
  }
  return pos;
}

uint8_t VK16D32::printf(uint8_t pos, const char *format, ...) {
  char buffer[32];
  va_list arg;
  va_start(arg, format);
  int ret = vsnprintf(buffer, sizeof(buffer), format, arg);
  va_end(arg);
  if (ret <= 0)
    return pos;
  return this->print(pos, buffer);
}

uint8_t VK16D32::printf(const char *format, ...) {
  char buffer[32];
  va_list arg;
  va_start(arg, format);
  int ret = vsnprintf(buffer, sizeof(buffer), format, arg);
  va_end(arg);
  if (ret <= 0)
    return 0;
  return this->print(0, buffer);
}

uint8_t VK16D32::strftime(uint8_t pos, const char *format, ESPTime time) {
  char buffer[32];
  size_t ret = time.strftime(buffer, sizeof(buffer), format);
  if (ret == 0)
    return pos;
  return this->print(pos, buffer);
}

uint8_t VK16D32::strftime(const char *format, ESPTime time) { return this->strftime(0, format, time); }

}  // namespace vk16d32
}  // namespace esphome
