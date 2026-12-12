#include "star_injector.h"

#include "esphome/core/log.h"

#include <cmath>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <soc/gpio_reg.h>
#include <soc/soc.h>

namespace esphome::star_injector {

static const char *const TAG = "star_injector";

static constexpr uint16_t CMD_READ_MEASURED_VALUES_SEN63C = 0x0471;
static constexpr uint16_t CMD_SET_TEMPERATURE_OFFSET = 0x60B2;
static constexpr uint16_t CMD_DEVICE_RESET = 0xD304;

// Standard mode: tLOW >= 4.7 us, tHIGH >= 4.0 us. With the setup waits this gives ~60 kHz.
static constexpr uint32_t HALF_US = 5;
// A sensor never stretches the clock this long, and a pull-up never takes this long:
// something else holds the line low
static constexpr uint32_t LINE_TIMEOUT_US = 1000;
// With no host traffic at all (host off or bus quiet), write anyway after this
static constexpr uint32_t NO_TRAFFIC_TIMEOUT_MS = 30000;
// Sniffer: give up on a transaction when the lines stop changing (STOP missed) ...
static constexpr int64_t SNIFF_STALL_US = 1000;
// ... or when it runs this long (a 48-byte read at 78 kHz takes ~5.6 ms)
static constexpr int64_t SNIFF_MAX_US = 10000;
// Samples a new line state must hold to count (~0.1 us each, SCL is high ~5 us)
static constexpr uint32_t SNIFF_FILTER = 4;

static uint8_t crc8(uint8_t hi, uint8_t lo) {
  uint8_t crc = 0xFF;
  for (uint8_t b : {hi, lo}) {
    crc ^= b;
    for (int i = 0; i < 8; i++)
      crc = (crc & 0x80) ? (crc << 1) ^ 0x31 : crc << 1;
  }
  return crc;
}

// ---------------------------------------------------------------- sniffer (ISR)

// SDA falling edge. When SCL is high that is a START: stay in the interrupt and poll
// both lines until the STOP. Polling sees every SCL edge within a fraction of a
// microsecond, where one interrupt per clock arrives too late on the C3 (SCL is high
// for only ~5 us on this bus). ~2.6 ms for the MG24's 22-byte read every ~10 s.
void IRAM_ATTR StarInjector::gpio_intr(StarInjector *arg) { arg->capture_isr_(); }

void IRAM_ATTR StarInjector::capture_isr_() {
  const uint32_t sda = this->sda_mask_, scl = this->scl_mask_, both = sda | scl;
  uint32_t prev = REG_READ(GPIO_IN_REG) & both;

  // Not SCL high + SDA low: a data bit of a transaction whose START we missed. Ignore.
  if (prev == scl) {
    uint8_t data[SNIFF_MAX_BYTES];
    uint8_t len = 0;
    uint16_t bits = 0;
    uint8_t byte = 0;
    const int64_t start = esp_timer_get_time();
    int64_t last_change = start;
    bool changed = false;
    uint32_t spins = 0;
    uint32_t candidate = prev;
    uint32_t stable = SNIFF_FILTER;

    while (true) {
      // Reading the clock costs ~1 us: only every 32 samples. SCL stays high ~5 us,
      // so a rising edge is still seen while SDA is valid.
      if (++spins % 32 == 0) {
        const int64_t now = esp_timer_get_time();
        if (changed) {
          last_change = now;
          changed = false;
        } else if (now - last_change > SNIFF_STALL_US) {
          break;
        }
        if (now - start > SNIFF_MAX_US)
          break;
      }
      // Glitch filter: a new line state counts only once it reads the same SNIFF_FILTER
      // times in a row. The C3 inputs have no filter, and slow I2C edges can cross the
      // threshold more than once: one extra SCL edge would shift every following bit.
      const uint32_t raw = REG_READ(GPIO_IN_REG) & both;
      if (raw != candidate) {
        candidate = raw;
        stable = 0;
        continue;
      }
      if (stable < SNIFF_FILTER)
        stable++;
      if (stable < SNIFF_FILTER || raw == prev)
        continue;
      const uint32_t in = raw;
      changed = true;

      if ((in & scl) && !(prev & scl)) {
        // SCL rose: SDA holds the bit. The 9th clock is the ACK and completes the byte.
        if (bits % 9 < 8) {
          byte = (byte << 1) | ((in & sda) ? 1 : 0);
        } else if (len < SNIFF_MAX_BYTES) {
          data[len++] = byte;
        }
        bits++;
      } else if ((in & scl) && (prev & scl)) {
        // SDA changed while SCL stayed high: STOP (rising) or repeated START (falling)
        if (in & sda)
          break;
        this->push_txn_isr_(data, len);
        len = 0;
        bits = 0;
        byte = 0;
      }
      prev = in;
    }
    this->push_txn_isr_(data, len);
    this->txn_count_ = this->txn_count_ + 1;
    this->last_edge_us_ = static_cast<uint32_t>(esp_timer_get_time());
  }
  // SDA edges during the capture latched the interrupt again: drop them
  REG_WRITE(GPIO_STATUS_W1TC_REG, sda);
}

void IRAM_ATTR StarInjector::push_txn_isr_(const uint8_t *data, uint8_t len) {
  if (len == 0)
    return;
  const uint8_t next = (this->ring_head_ + 1) % SNIFF_RING;
  if (next == this->ring_tail_) {
    this->dropped_ = this->dropped_ + 1;
    return;
  }
  SniffedTxn &t = this->ring_[this->ring_head_];
  t.len = len;
  for (uint8_t i = 0; i < len; i++)
    t.data[i] = data[i];
  this->ring_head_ = next;
}

// ---------------------------------------------------------------- setup / loop

void StarInjector::setup() {
  this->sda_ = static_cast<gpio_num_t>(this->sda_pin_->get_pin());
  this->scl_ = static_cast<gpio_num_t>(this->scl_pin_->get_pin());
  this->sda_mask_ = 1u << this->sda_;
  this->scl_mask_ = 1u << this->scl_;

  // Not pin->setup(): with an output-only mode it would drive the bus push-pull.
  // Release first, then open-drain with input enabled and no internal pull-ups:
  // the ALPSTUGA already has its pull-ups.
  gpio_set_level(this->sda_, 1);
  gpio_set_level(this->scl_, 1);
  gpio_config_t conf{};
  conf.pin_bit_mask = (1ULL << this->sda_) | (1ULL << this->scl_);
  conf.mode = GPIO_MODE_INPUT_OUTPUT_OD;
  conf.pull_up_en = GPIO_PULLUP_DISABLE;
  conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
  conf.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&conf);

  // Counters start at 0, not unknown
  if (this->host_resets_sensor_ != nullptr)
    this->host_resets_sensor_->publish_state(0);
  if (this->frame_errors_sensor_ != nullptr)
    this->frame_errors_sensor_->publish_state(0);
  this->publish_write_state_();

  this->last_edge_us_ = micros();
  this->sda_pin_->attach_interrupt(StarInjector::gpio_intr, this, gpio::INTERRUPT_FALLING_EDGE);
}

void StarInjector::request_write() {
  this->pending_ = true;
  this->pending_since_ = millis();
  this->txns_at_request_ = this->txn_count_;
}

void StarInjector::loop() {
  this->drain_sniffer_();

  const uint32_t now = millis();
  if (!this->started_) {
    if (now < this->initial_delay_)
      return;
    this->started_ = true;
    this->request_write();
  }

  if (!this->pending_ && this->rewrite_interval_ != 0 && this->write_count_ != 0 &&
      now - this->last_ok_ms_ >= this->rewrite_interval_)
    this->request_write();

  if (this->pending_)
    this->try_write_(now);
}

// ---------------------------------------------------------------- decoder (loop)

void StarInjector::drain_sniffer_() {
  while (this->ring_tail_ != this->ring_head_) {
    const SniffedTxn &t = this->ring_[this->ring_tail_];
    if (this->log_traffic_) {
      char hex[SNIFF_MAX_BYTES * 3 + 1];
      size_t p = 0;
      for (uint8_t i = 0; i < t.len; i++)
        p += snprintf(hex + p, sizeof(hex) - p, i ? " %02X" : "%02X", t.data[i]);
      ESP_LOGD(TAG, "Bus: %s", hex);
    }
    this->decode_(t.data, t.len);
    this->ring_tail_ = (this->ring_tail_ + 1) % SNIFF_RING;
  }

  const uint32_t dropped = this->dropped_;
  if (dropped != this->dropped_reported_) {
    ESP_LOGW(TAG, "Sniffer: %" PRIu32 " transactions dropped (ring full)", dropped - this->dropped_reported_);
    this->dropped_reported_ = dropped;
    this->frame_error_();
  }

  const uint32_t txns = this->txn_count_;
  const uint32_t now = millis();
  if (this->bus_transactions_sensor_ != nullptr && txns != this->txns_published_ &&
      now - this->txns_published_ms_ >= 10000) {
    this->txns_published_ = txns;
    this->txns_published_ms_ = now;
    this->bus_transactions_sensor_->publish_state(txns);
  }
}

bool StarInjector::words_(const uint8_t *data, size_t n_words, uint16_t *out) {
  for (size_t i = 0; i < n_words; i++) {
    const uint8_t *p = data + i * 3;
    if (crc8(p[0], p[1]) != p[2])
      return false;
    out[i] = (p[0] << 8) | p[1];
  }
  return true;
}

void StarInjector::frame_error_() {
  this->frame_errors_++;
  if (this->frame_errors_sensor_ != nullptr)
    this->frame_errors_sensor_->publish_state(this->frame_errors_);
}

void StarInjector::decode_(const uint8_t *data, size_t len) {
  if (len < 1)
    return;
  if ((data[0] >> 1) != this->address_) {
    // Only the SEN63C is on this bus: another address means a corrupted capture
    ESP_LOGV(TAG, "Unexpected address byte 0x%02X", data[0]);
    this->frame_error_();
    return;
  }

  if ((data[0] & 1) == 0) {
    // Write: command, then optional argument words
    if (len < 3)
      return;
    const uint16_t cmd = (data[1] << 8) | data[2];
    this->last_cmd_ = cmd;

    if (cmd == CMD_DEVICE_RESET) {
      this->host_resets_++;
      ESP_LOGI(TAG, "Host reset the sensor (0xD304)");
      if (this->host_resets_sensor_ != nullptr)
        this->host_resets_sensor_->publish_state(this->host_resets_);
      // The reset cleared our slot: write again once the host is done
      if (this->started_)
        this->request_write();
    } else if (cmd == CMD_SET_TEMPERATURE_OFFSET) {
      uint16_t w[4];
      if (len != 3 + 4 * 3 || !this->words_(data + 3, 4, w)) {
        this->frame_error_();
        return;
      }
      const float offset = static_cast<int16_t>(w[0]) / 200.0f;
      const uint16_t slot = w[3];
      ESP_LOGD(TAG, "Host STAR slot %u: offset %.3f °C, slope %.4f, time constant %u s", slot, offset,
               static_cast<int16_t>(w[1]) / 10000.0f, w[2]);
      if (slot == this->slot_) {
        ESP_LOGW(TAG, "Host wrote our slot %u: it overrides our offset until the next rewrite", slot);
        if (this->written_offset_sensor_ != nullptr)
          this->written_offset_sensor_->publish_state(offset);
      }
      if (slot < 5 && this->host_offset_sensors_[slot] != nullptr)
        this->host_offset_sensors_[slot]->publish_state(offset);
    }
    return;
  }

  // Read: the response to the last command
  const uint16_t cmd = this->last_cmd_;
  this->last_cmd_ = 0;
  if (cmd != CMD_READ_MEASURED_VALUES_SEN63C)
    return;
  uint16_t w[7];
  if (len != 1 + 7 * 3 || !this->words_(data + 1, 7, w)) {
    ESP_LOGW(TAG, "Bad measured values frame (%u bytes)", (unsigned) len);
    this->frame_error_();
    return;
  }
  auto pm = [](uint16_t v) { return v == 0xFFFF ? NAN : v / 10.0f; };
  auto publish = [](sensor::Sensor *s, float v) {
    if (s != nullptr)
      s->publish_state(v);
  };
  publish(this->pm_1_0_sensor_, pm(w[0]));
  publish(this->pm_2_5_sensor_, pm(w[1]));
  publish(this->pm_4_0_sensor_, pm(w[2]));
  publish(this->pm_10_0_sensor_, pm(w[3]));
  publish(this->humidity_sensor_, w[4] == 0x7FFF ? NAN : static_cast<int16_t>(w[4]) / 100.0f);
  publish(this->temperature_sensor_, w[5] == 0x7FFF ? NAN : static_cast<int16_t>(w[5]) / 200.0f);
  publish(this->co2_sensor_, (w[6] == 0x7FFF || w[6] == 0xFFFF) ? NAN : static_cast<float>(w[6]));
}

// ---------------------------------------------------------------- injector

void StarInjector::try_write_(uint32_t now) {
  // Write just after a host transaction, so the next poll is ~10 s away
  const bool traffic = this->txn_count_ != this->txns_at_request_;
  if (!traffic && now - this->pending_since_ < NO_TRAFFIC_TIMEOUT_MS)
    return;
  if (micros() - this->last_edge_us_ < this->idle_time_ * 1000)
    return;

  const int16_t offset =
      static_cast<int16_t>(std::lround(std::fmax(-32768.0f, std::fmin(32767.0f, this->offset_ * 200.0f))));
  const int16_t slope =
      static_cast<int16_t>(std::lround(std::fmax(-32768.0f, std::fmin(32767.0f, this->slope_ * 10000.0f))));
  const uint16_t words[4] = {static_cast<uint16_t>(offset), static_cast<uint16_t>(slope), this->time_constant_,
                             this->slot_};

  uint8_t frame[1 + 2 + 4 * 3];
  size_t n = 0;
  frame[n++] = this->address_ << 1;
  frame[n++] = CMD_SET_TEMPERATURE_OFFSET >> 8;
  frame[n++] = CMD_SET_TEMPERATURE_OFFSET & 0xFF;
  for (uint16_t w : words) {
    const uint8_t hi = w >> 8, lo = w & 0xFF;
    frame[n++] = hi;
    frame[n++] = lo;
    frame[n++] = crc8(hi, lo);
  }

  this->last_result_ = this->write_frame_(frame, n);
  if (this->last_result_ == Result::OK) {
    this->pending_ = false;
    this->write_count_++;
    this->last_ok_ms_ = now;
    ESP_LOGI(TAG, "Slot %u: offset %.3f °C, slope %.4f, time constant %u s written", this->slot_, offset / 200.0f,
             slope / 10000.0f, this->time_constant_);
    if (this->written_offset_sensor_ != nullptr)
      this->written_offset_sensor_->publish_state(offset / 200.0f);
  } else {
    // Try again after the next host transaction
    this->fail_count_++;
    this->pending_since_ = now;
    this->txns_at_request_ = this->txn_count_;
    ESP_LOGW(TAG,
             "Write failed: %s at byte %u of %u (SDA %s, SCL %s now; %" PRIu32
             " host transactions seen), retrying after the next poll",
             this->get_last_result(), this->fail_byte_, (unsigned) n, gpio_get_level(this->sda_) ? "high" : "LOW",
             gpio_get_level(this->scl_) ? "high" : "LOW", (uint32_t) this->txn_count_);
  }
  this->publish_write_state_();
}

void StarInjector::publish_write_state_() {
  if (this->writes_sensor_ != nullptr)
    this->writes_sensor_->publish_state(this->write_count_);
  if (this->write_failures_sensor_ != nullptr)
    this->write_failures_sensor_->publish_state(this->fail_count_);
  if (this->last_result_text_sensor_ != nullptr)
    this->last_result_text_sensor_->publish_state(this->get_last_result());
}

bool StarInjector::wait_high_(gpio_num_t pin) {
  for (uint32_t t = 0; t < LINE_TIMEOUT_US; t++) {
    if (gpio_get_level(pin))
      return true;
    esp_rom_delay_us(1);
  }
  return false;
}

Result StarInjector::write_byte_(uint8_t value) {
  for (int bit = 7; bit >= 0; bit--) {
    const bool one = (value >> bit) & 1;
    esp_rom_delay_us(1);  // data hold after SCL fell
    gpio_set_level(this->sda_, one);
    esp_rom_delay_us(HALF_US);
    // A released SDA must have risen before the clock: the pull-up may be weak
    if (one && !this->wait_high_(this->sda_))
      return Result::SDA_STUCK;
    gpio_set_level(this->scl_, 1);
    if (!this->wait_high_(this->scl_))
      return Result::SCL_STUCK;
    esp_rom_delay_us(HALF_US);
    // Sent a 1 but SDA is low: another controller is talking. Leave SCL released.
    if (one && !gpio_get_level(this->sda_))
      return Result::ARBITRATION_LOST;
    gpio_set_level(this->scl_, 0);
  }
  // ACK bit: release SDA, the target pulls it low
  esp_rom_delay_us(1);
  gpio_set_level(this->sda_, 1);
  esp_rom_delay_us(HALF_US);
  gpio_set_level(this->scl_, 1);
  if (!this->wait_high_(this->scl_))
    return Result::SCL_STUCK;
  esp_rom_delay_us(HALF_US);
  const bool ack = !gpio_get_level(this->sda_);
  gpio_set_level(this->scl_, 0);
  return ack ? Result::OK : Result::NACK;
}

void StarInjector::stop_() {
  esp_rom_delay_us(1);
  gpio_set_level(this->sda_, 0);
  esp_rom_delay_us(HALF_US);
  gpio_set_level(this->scl_, 1);
  this->wait_high_(this->scl_);
  esp_rom_delay_us(HALF_US);
  gpio_set_level(this->sda_, 1);
  esp_rom_delay_us(HALF_US);
}

Result StarInjector::write_frame_(const uint8_t *data, size_t len) {
  this->fail_byte_ = 0;
  // Bus must be free: both lines high for 100 us
  for (int i = 0; i < 20; i++) {
    if (!gpio_get_level(this->sda_) || !gpio_get_level(this->scl_))
      return Result::BUS_BUSY;
    esp_rom_delay_us(5);
  }

  // ~2 ms with interrupts off, so Wi-Fi cannot stretch a clock phase mid-frame.
  // The sniffer interrupt is held off too: our own frame is not decoded.
  Result res = Result::OK;
  portENTER_CRITICAL(&this->lock_);
  if (!gpio_get_level(this->sda_) || !gpio_get_level(this->scl_)) {
    res = Result::BUS_BUSY;
  } else {
    // START: SDA falls while SCL is high
    gpio_set_level(this->sda_, 0);
    esp_rom_delay_us(HALF_US);
    gpio_set_level(this->scl_, 0);
    esp_rom_delay_us(HALF_US);
    size_t i = 0;
    for (; i < len && res == Result::OK; i++)
      res = this->write_byte_(data[i]);
    if (res != Result::OK)
      this->fail_byte_ = i - 1;
    if (res == Result::OK || res == Result::NACK)
      this->stop_();
  }
  // Whatever happened: both lines released
  gpio_set_level(this->sda_, 1);
  gpio_set_level(this->scl_, 1);
  // Our own SDA edges latched the START interrupt: drop them
  REG_WRITE(GPIO_STATUS_W1TC_REG, this->sda_mask_);
  portEXIT_CRITICAL(&this->lock_);
  return res;
}

const char *StarInjector::get_last_result() const {
  switch (this->last_result_) {
    case Result::NONE:
      return "not written yet";
    case Result::OK:
      return "ok";
    case Result::BUS_BUSY:
      return "bus busy";
    case Result::ARBITRATION_LOST:
      return "arbitration lost";
    case Result::NACK:
      return "not acknowledged";
    case Result::SCL_STUCK:
      return "SCL held low";
    case Result::SDA_STUCK:
      return "SDA held low";
  }
  return "unknown";
}

void StarInjector::dump_config() {
  ESP_LOGCONFIG(TAG,
                "STAR injector:\n"
                "  Address: 0x%02X\n"
                "  Slot: %u\n"
                "  Offset: %.3f °C\n"
                "  Slope: %.4f\n"
                "  Time constant: %u s\n"
                "  Initial delay: %" PRIu32 " ms\n"
                "  Rewrite interval: %" PRIu32 " ms\n"
                "  Idle time: %" PRIu32 " ms\n"
                "  Bus now: SDA %s, SCL %s (both should be high)\n"
                "  Host transactions so far: %" PRIu32,
                this->address_, this->slot_, this->offset_, this->slope_, this->time_constant_, this->initial_delay_,
                this->rewrite_interval_, this->idle_time_, gpio_get_level(this->sda_) ? "high" : "LOW",
                gpio_get_level(this->scl_) ? "high" : "LOW", (uint32_t) this->txn_count_);
  LOG_PIN("  SDA Pin: ", this->sda_pin_);
  LOG_PIN("  SCL Pin: ", this->scl_pin_);
  LOG_SENSOR("  ", "PM1.0", this->pm_1_0_sensor_);
  LOG_SENSOR("  ", "PM2.5", this->pm_2_5_sensor_);
  LOG_SENSOR("  ", "PM4.0", this->pm_4_0_sensor_);
  LOG_SENSOR("  ", "PM10", this->pm_10_0_sensor_);
  LOG_SENSOR("  ", "Humidity", this->humidity_sensor_);
  LOG_SENSOR("  ", "Temperature", this->temperature_sensor_);
  LOG_SENSOR("  ", "CO2", this->co2_sensor_);
}

}  // namespace esphome::star_injector
