#pragma once
// Bit-banged 2-wire probe for the VINKA VK16D32 LED driver (no public datasheet).
// Open-drain on both lines, so it can talk real I2C (address + ACK, MSB first) as well as
// TM1640/TM1650-style framing (no address, LSB first, with or without an ACK clock).
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "driver/gpio.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace vk_probe {

static const char *const TAG = "vk_probe";
inline gpio_num_t sda_pin = GPIO_NUM_NC;
inline gpio_num_t scl_pin = GPIO_NUM_NC;
inline uint32_t half_us = 10;

inline void setup(int sda, int scl, uint32_t khz) {
  sda_pin = (gpio_num_t) sda;
  scl_pin = (gpio_num_t) scl;
  half_us = khz == 0 ? 10 : (500 / khz > 0 ? 500 / khz : 1);
  for (gpio_num_t p : {sda_pin, scl_pin}) {
    gpio_reset_pin(p);
    gpio_set_direction(p, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_pull_mode(p, GPIO_PULLUP_ONLY);  // weak; the board's own pull-ups win
    gpio_set_level(p, 1);
  }
  ESP_LOGI(TAG, "SDA=GPIO%d SCL=GPIO%d, %u us half period", sda, scl, (unsigned) half_us);
}

inline void wait() { esphome::delayMicroseconds(half_us); }
inline void sda(bool v) { gpio_set_level(sda_pin, v); }
inline bool scl_high() {
  gpio_set_level(scl_pin, 1);
  for (int i = 0; i < 1000; i++) {  // allow clock stretching, up to ~1 ms
    if (gpio_get_level(scl_pin))
      return true;
    esphome::delayMicroseconds(1);
  }
  return false;
}
inline void scl_low() { gpio_set_level(scl_pin, 0); }

inline void start() {
  sda(1);
  scl_high();
  wait();
  sda(0);
  wait();
  scl_low();
  wait();
}

inline void stop() {
  sda(0);
  wait();
  scl_high();
  wait();
  sda(1);
  wait();
}

// Returns 1 = ACK, 0 = NACK, -1 = no ACK clock sent
inline int write_byte(uint8_t b, bool lsb_first, bool ack_clock) {
  for (int i = 0; i < 8; i++) {
    bool bit = lsb_first ? (b >> i) & 1 : (b >> (7 - i)) & 1;
    sda(bit);
    wait();
    scl_high();
    wait();
    scl_low();
  }
  if (!ack_clock) {
    sda(1);
    return -1;
  }
  sda(1);
  wait();
  scl_high();
  wait();
  int ack = gpio_get_level(sda_pin) == 0;
  scl_low();
  wait();
  return ack;
}

inline bool idle_ok(std::string &out) {
  bool s = gpio_get_level(sda_pin), c = gpio_get_level(scl_pin);
  if (s && c)
    return true;
  char buf[64];
  snprintf(buf, sizeof(buf), "bus not idle (SDA=%d SCL=%d): is the MG24 still driving it?", s, c);
  out = buf;
  ESP_LOGW(TAG, "%s", buf);
  return false;
}

// frames: "70 21; 70 81; 70 00 FF FF" -> each ';'-separated group is START bytes... STOP.
// Result per byte: hex followed by + (ACK), - (NACK) or nothing (no ACK clock).
inline std::string send_frames(const std::string &frames, bool lsb_first, bool ack_clock) {
  std::string out;
  if (!idle_ok(out))
    return out;
  size_t pos = 0;
  while (pos <= frames.size()) {
    size_t end = frames.find(';', pos);
    if (end == std::string::npos)
      end = frames.size();
    std::string frame = frames.substr(pos, end - pos);
    pos = end + 1;

    std::vector<uint8_t> bytes;
    const char *p = frame.c_str();
    char *next;
    while (true) {
      long v = strtol(p, &next, 16);
      if (next == p)
        break;
      bytes.push_back((uint8_t) v);
      p = next;
    }
    if (bytes.empty())
      continue;

    start();
    if (!out.empty())
      out += "; ";
    for (uint8_t b : bytes) {
      int ack = write_byte(b, lsb_first, ack_clock);
      char buf[8];
      snprintf(buf, sizeof(buf), "%02X%s ", b, ack == 1 ? "+" : ack == 0 ? "-" : "");
      out += buf;
    }
    stop();
    if (!out.empty() && out.back() == ' ')
      out.pop_back();
  }
  ESP_LOGI(TAG, "%s", out.c_str());
  return out;
}

inline uint8_t read_byte(bool ack) {
  uint8_t b = 0;
  sda(1);
  for (int i = 0; i < 8; i++) {
    wait();
    scl_high();
    wait();
    b = (b << 1) | (gpio_get_level(sda_pin) ? 1 : 0);
    scl_low();
  }
  sda(ack ? 0 : 1);  // ACK all but the last byte
  wait();
  scl_high();
  wait();
  scl_low();
  sda(1);
  return b;
}

// Real I2C read: optional register bytes, repeated START, then count bytes.
inline std::string read(uint8_t addr, const std::string &reg, int count) {
  std::string out;
  if (!idle_ok(out))
    return out;
  std::vector<uint8_t> regs;
  const char *p = reg.c_str();
  char *next;
  while (true) {
    long v = strtol(p, &next, 16);
    if (next == p)
      break;
    regs.push_back((uint8_t) v);
    p = next;
  }
  if (count < 1)
    count = 1;
  if (count > 64)
    count = 64;

  start();
  if (!regs.empty()) {
    if (write_byte(addr << 1, false, true) != 1) {
      stop();
      return out = "NACK on address (write)";
    }
    for (uint8_t r : regs) {
      if (write_byte(r, false, true) != 1) {
        stop();
        return out = "NACK on register byte";
      }
    }
    start();  // repeated START
  }
  if (write_byte((addr << 1) | 1, false, true) != 1) {
    stop();
    return out = "NACK on address (read): the chip may not support reads";
  }
  for (int i = 0; i < count; i++) {
    char buf[4];
    snprintf(buf, sizeof(buf), "%02X ", read_byte(i < count - 1));
    out += buf;
  }
  stop();
  out.pop_back();
  ESP_LOGI(TAG, "read: %s", out.c_str());
  return out;
}

// Replaces every "XX" in a frame template with the byte value as hex.
inline std::string fill(const std::string &tmpl, int value) {
  char b[3];
  snprintf(b, sizeof(b), "%02X", value & 0xFF);
  std::string s = tmpl;
  for (size_t i = s.find("XX"); i != std::string::npos; i = s.find("XX", i + 2))
    s.replace(i, 2, b);
  return s;
}

// Real-I2C address scan (MSB first, ACK clock). TM1650-style chips also "answer" here:
// their command bytes 0x48 and 0x68..0x6E show up as 0x24 and 0x34..0x37.
inline std::string scan() {
  std::string out;
  if (!idle_ok(out))
    return out;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    start();
    int ack = write_byte(a << 1, false, true);
    stop();
    if (ack == 1) {
      char buf[8];
      snprintf(buf, sizeof(buf), "0x%02X ", a);
      out += buf;
    }
  }
  out = out.empty() ? std::string("no ACK at any address") : "ACK at " + out;
  ESP_LOGI(TAG, "%s", out.c_str());
  return out;
}

}  // namespace vk_probe
