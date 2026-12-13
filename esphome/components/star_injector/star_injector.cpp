#include "star_injector.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cmath>
#include <cstring>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <soc/gpio_reg.h>
#include <soc/soc.h>

namespace esphome::star_injector {

static const char *const TAG = "star_injector";

static constexpr uint16_t CMD_READ_MEASURED_VALUES_SEN63C = 0x0471;
static constexpr uint16_t CMD_READ_MEASURED_VALUES_SEN66 = 0x0300;
static constexpr uint16_t CMD_SET_TEMPERATURE_OFFSET = 0x60B2;
static constexpr uint16_t CMD_DEVICE_RESET = 0xD304;
static constexpr uint16_t CMD_START_MEASUREMENT = 0x0021;
static constexpr uint16_t CMD_STOP_MEASUREMENT = 0x0104;
static constexpr uint16_t CMD_CO2_FORCED_RECALIBRATION = 0x6707;
static constexpr uint16_t CMD_CO2_FACTORY_RESET = 0x6754;
static constexpr uint16_t CMD_CO2_AUTOMATIC_SELF_CALIBRATION = 0x6711;
static constexpr uint16_t CMD_SENSOR_ALTITUDE = 0x6736;
static constexpr uint16_t CMD_AMBIENT_PRESSURE = 0x6720;
static constexpr uint16_t CMD_START_FAN_CLEANING = 0x5607;
static constexpr uint16_t CMD_VOC_ALGORITHM_TUNING = 0x60D0;
static constexpr uint16_t CMD_NOX_ALGORITHM_TUNING = 0x60E1;
static constexpr uint16_t CMD_VOC_ALGORITHM_STATE = 0x6181;

// After Stop Measurement: at least 1400 ms before an idle-mode command (datasheet, FRC sequence)
static constexpr uint32_t CO2_STOP_WAIT_MS = 1400;
static constexpr uint32_t CO2_FRC_EXEC_MS = 500;
static constexpr uint32_t CO2_FACTORY_RESET_EXEC_MS = 1400;
static constexpr uint32_t CO2_ASC_EXEC_MS = 20;
// FRC needs the sensor measuring for at least 3 min
static constexpr uint32_t CO2_FRC_MIN_MEASURING_MS = 3 * 60 * 1000;
// SEN63C: the first 24 s after Start Measurement condition the CO2 sensor. Stopping in that time
// and then sending FRC/ASC/factory reset, or starting again within 24 s, sets the sticky CO2-1
// error (datasheet 4.8.1). So no CO2 sequence until 24 s (plus margin) after any start.
static constexpr uint32_t CO2_CONDITIONING_MS = 30000;
// Datasheet recommended operating range: above 10 °C, 20 to 80 %RH. Outside it CO2 precision
// is reduced, so a forced recalibration there would calibrate in the error
static constexpr float CO2_FRC_MIN_TEMPERATURE = 10.0f;
static constexpr float CO2_FRC_MIN_HUMIDITY = 20.0f;
static constexpr float CO2_FRC_MAX_HUMIDITY = 80.0f;
// Altitude, VOC/NOx tuning and state, fan cleaning: 20 ms execution time
static constexpr uint32_t IDLE_CMD_EXEC_MS = 20;
// Fan cleaning runs 10 s; wait at least that long before starting again
static constexpr uint32_t FAN_CLEANING_MS = 10500;
// SEN66: read the VOC algorithm state this often (works while measuring) ...
static constexpr uint32_t VOC_STATE_READ_INTERVAL_MS = 10 * 60 * 1000;
// ... and save it to flash at most this often (and before an OTA or restart)
static constexpr uint32_t VOC_STATE_SAVE_INTERVAL_MS = 60 * 60 * 1000;
static constexpr uint32_t VOC_STATE_MAGIC = 0x564F4331;  // "VOC1"
static constexpr uint32_t HOUR_MS = 60 * 60 * 1000;
// Ambient pressure write failed: try again after
static constexpr uint32_t PRESSURE_RETRY_MS = 10000;
static constexpr float AMBIENT_PRESSURE_MIN_HPA = 700.0f;
static constexpr float AMBIENT_PRESSURE_MAX_HPA = 1200.0f;
// Bus busy / arbitration lost: retry each loop (~16 ms) this many times
static constexpr uint16_t CO2_MAX_TRIES = 60;
// Stop Measurement failed after this many polls: give up
static constexpr uint8_t CO2_MAX_STOP_FAILURES = 3;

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
// SEN66 bridge: read the SEN66 this long after the host's poll (polls are ~9.9 s apart),
// so the values the host gets next are a few seconds old at most
static constexpr uint32_t BRIDGE_READ_AFTER_POLL_MS = 7000;
// No host polls (host off or not polling): read this often anyway, for Home Assistant
static constexpr uint32_t BRIDGE_STANDALONE_INTERVAL_MS = 10000;
// Older than this, the cached values are not given to the host any more
static constexpr uint32_t BRIDGE_MAX_AGE_MS = 30000;
// Read Measured Values SEN66: 9 words with CRC
static constexpr size_t SEN66_REPLY_LEN = 27;
// Get Product Name: string<32>, 16 words with CRC. Works in idle and measurement mode.
static constexpr uint16_t CMD_GET_PRODUCT_NAME = 0xD014;
static constexpr size_t PRODUCT_NAME_LEN = 48;
// Product name not readable (sensor resetting, bus busy): try again after
static constexpr uint32_t DETECT_RETRY_MS = 5000;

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
    uint64_t nack = 0;
    uint16_t bits = 0;
    uint8_t byte = 0;
    const int64_t start = esp_timer_get_time();
    int64_t last_change = start;
    bool changed = false;
    uint32_t spins = 0;
    uint32_t candidate = prev;
    uint32_t stable = SNIFF_FILTER;
    // SEN66 bridge: answering the host's read of 0x0471 by pulling SDA low for our 0 bits
    // over the SEN66's all-ones reply (the bus is wired-AND)
    const bool armed = this->host_read_armed_ && this->reply_ok_;
    this->host_read_armed_ = false;
    bool answering = false;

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
          // 9th clock: SDA high means the receiver did not acknowledge
          if (in & sda)
            nack |= 1ULL << len;
          data[len++] = byte;
          // Our read address, acknowledged: answer from the next clock on
          if (armed && len == 1 && byte == ((this->address_ << 1) | 1) && !(nack & 1))
            answering = true;
        }
        bits++;
      } else if (answering && !(in & scl) && (prev & scl)) {
        // SCL fell: set up the next bit. Our SDA changes only while SCL is low, never a START/STOP.
        const uint32_t pos = bits - 9;  // clocks since the address byte's ACK
        const uint32_t byte_i = pos / 9, bit_i = pos % 9;
        // 1 bits, the ACK clocks (the host acknowledges) and anything past the reply: released
        const bool release =
            bit_i == 8 || byte_i >= SEN63C_REPLY_LEN || ((this->reply_[byte_i] >> (7 - bit_i)) & 1);
        REG_WRITE(release ? GPIO_OUT_W1TS_REG : GPIO_OUT_W1TC_REG, sda);
      } else if ((in & scl) && (prev & scl)) {
        // SDA changed while SCL stayed high: STOP (rising) or repeated START (falling)
        if (in & sda)
          break;
        this->push_txn_isr_(data, len, nack);
        len = 0;
        nack = 0;
        bits = 0;
        byte = 0;
      }
      prev = in;
    }
    if (answering) {
      REG_WRITE(GPIO_OUT_W1TS_REG, sda);
      this->answered_ = this->answered_ + 1;
    }
    // The host's SEN63C read command: its read follows ~20 ms later
    if (this->bridge_active_ && len == 3 && data[0] == (this->address_ << 1) && data[1] == 0x04 && data[2] == 0x71)
      this->host_read_armed_ = true;
    this->push_txn_isr_(data, len, nack);
    this->txn_count_ = this->txn_count_ + 1;
    this->last_edge_us_ = static_cast<uint32_t>(esp_timer_get_time());
  }
  // SDA edges during the capture latched the interrupt again: drop them
  REG_WRITE(GPIO_STATUS_W1TC_REG, sda);
}

void IRAM_ATTR StarInjector::push_txn_isr_(const uint8_t *data, uint8_t len, uint64_t nack) {
  if (len == 0)
    return;
  const uint8_t next = (this->ring_head_ + 1) % SNIFF_RING;
  if (next == this->ring_tail_) {
    this->dropped_ = this->dropped_ + 1;
    return;
  }
  SniffedTxn &t = this->ring_[this->ring_head_];
  t.len = len;
  t.nack = nack;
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

  // Read the ASC setting along with the next CO2 sequence: stopping the sensor only for that
  // would cost 24 s of CO2 conditioning and restart the 3 min FRC wait after every flash
  if (this->co2_asc_binary_sensor_ != nullptr)
    this->asc_read_with_next_ = true;
  // A boot of the XIAO alone (flash, OTA, crash) leaves the sensor measuring. On a power-up the
  // sensor starts too; the host's reset and start, if we see them, set this again
  const esp_reset_reason_t reason = esp_reset_reason();
  const bool power_up = reason == ESP_RST_POWERON || reason == ESP_RST_BROWNOUT;
  this->measuring_since_ms_ = power_up ? millis() : millis() - CO2_FRC_MIN_MEASURING_MS;

  // SEN66 VOC learning kept in flash: put it back when the sensor started from scratch
  if (this->bridge_ && this->voc_backup_) {
    this->voc_pref_ = global_preferences->make_preference<VocStateBackup>(fnv1_hash("star_injector_voc_state"));
    VocStateBackup b{};
    if (this->voc_pref_.load(&b) && b.magic == VOC_STATE_MAGIC) {
      std::memcpy(this->voc_state_, b.state, sizeof(this->voc_state_));
      this->voc_state_valid_ = true;
      this->voc_state_saved_once_ = true;
      this->voc_state_saved_ms_ = millis();
      this->voc_restore_pending_ = power_up;
      this->voc_learning_(power_up ? "restoring the backup" : "backed up");
    } else {
      this->voc_learning_("learning, no backup yet");
    }
  }
  // Fan cleaning: operating hours since the last one, kept across reboots. Counted even with
  // automatic cleaning off, so the interval can be set at runtime.
  this->fan_pref_ = global_preferences->make_preference<uint32_t>(fnv1_hash("star_injector_fan_hours"));
  if (!this->fan_pref_.load(&this->fan_hours_))
    this->fan_hours_ = 0;
  this->fan_hour_ms_ = millis();
  if (this->fan_cleaning_hours_sensor_ != nullptr)
    this->fan_cleaning_hours_sensor_->publish_state(this->fan_hours_);
  if (this->pressure_source_ != nullptr)
    this->pressure_source_->add_on_state_callback([this](float hpa) { this->set_ambient_pressure_compensation(hpa); });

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
  // The bridge runs from boot on; everything else waits for the initial delay
  if (this->bridge_)
    this->bridge_loop_(now);
  if (!this->started_) {
    if (now < this->initial_delay_)
      return;
    this->started_ = true;
    this->request_write();
  }

  if (!this->pending_ && this->rewrite_interval_ != 0 && this->write_count_ != 0 &&
      now - this->last_ok_ms_ >= this->rewrite_interval_)
    this->request_write();

  // Our offset write waits while the CO2 sequence owns the sensor
  if (this->pending_ && this->co2_phase_ == Co2Phase::NONE)
    this->try_write_(now);

  this->fan_loop_(now);
  this->pressure_loop_(now);
  this->co2_loop_(now);
}

// ---------------------------------------------------------------- decoder (loop)

void StarInjector::drain_sniffer_() {
  while (this->ring_tail_ != this->ring_head_) {
    const SniffedTxn &t = this->ring_[this->ring_tail_];
    if (this->log_traffic_) {
      // A '-' after a byte: not acknowledged. Normal on the last byte of a read (the
      // controller ends the read that way); anywhere else the receiver refused it.
      char hex[SNIFF_MAX_BYTES * 4 + 1];
      size_t p = 0;
      for (uint8_t i = 0; i < t.len; i++)
        p += snprintf(hex + p, sizeof(hex) - p, i ? " %02X%s" : "%02X%s", t.data[i],
                      (t.nack >> i) & 1 ? "-" : "");
      ESP_LOGD(TAG, "Bus: %s", hex);
    }
    this->decode_(t.data, t.len, t.nack);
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

void StarInjector::decode_(const uint8_t *data, size_t len, uint64_t nack) {
  if (len < 1)
    return;
  if ((data[0] >> 1) == this->address_ && (nack & 1)) {
    // The sensor did not answer its address: busy, or nothing to send
    if (data[0] & 1) {
      this->nacked_reads_++;
      ESP_LOGW(TAG, "Sensor did not answer the host's read after command 0x%04X (address NACK, %" PRIu32 " so far)",
               this->last_cmd_, this->nacked_reads_);
      this->last_cmd_ = 0;
    } else {
      ESP_LOGW(TAG, "Sensor did not acknowledge the host's write (address NACK)");
    }
    return;
  }
  if ((data[0] & 1) == 0 && len >= 3 && (nack & 0b110))
    ESP_LOGW(TAG, "Sensor did not acknowledge the command bytes %02X %02X", data[1], data[2]);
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
      this->measuring_since_ms_ = millis();
      // The reset turned ASC back on (volatile), and cut short any CO2 sequence
      if (this->asc_desired_ == 0)
        this->asc_pending_ = true;
      if (this->co2_asc_binary_sensor_ != nullptr)
        this->co2_asc_binary_sensor_->publish_state(true);
      this->asc_read_with_next_ = false;
      // Everything else volatile is back at the defaults too
      if (this->altitude_ != ALTITUDE_UNSET)
        this->altitude_pending_ = true;
      this->pressure_applied_ = 0;
      this->voc_tuning_applied_ = VOC_TUNING_DEFAULT;
      this->nox_tuning_applied_ = NOX_TUNING_DEFAULT;
      this->voc_set_state_after_ = false;
      // and the VOC algorithm learns from scratch: put our backup back
      if (this->voc_backup_ && this->voc_state_valid_) {
        this->voc_restore_pending_ = true;
        this->voc_learning_("sensor reset, restoring the backup");
      }
      if (this->co2_phase_ != Co2Phase::NONE && this->co2_phase_ != Co2Phase::WAIT_POLL) {
        ESP_LOGW(TAG, "Host reset the sensor during the CO2 sequence: running it again after the next poll");
        this->co2_phase_ = Co2Phase::NONE;
      }
      // The reset cleared our slot: write again once the host is done
      if (this->started_)
        this->request_write();
    } else if (cmd == CMD_READ_MEASURED_VALUES_SEN63C || cmd == CMD_READ_MEASURED_VALUES_SEN66) {
      this->host_polls_++;
      this->host_poll_ms_ = millis();
      if (this->co2_phase_ != Co2Phase::NONE && this->co2_phase_ != Co2Phase::WAIT_POLL)
        ESP_LOGW(TAG, "Host polled while the sensor was stopped for the CO2 sequence: it got no values this time");
    } else if (cmd == CMD_START_FAN_CLEANING) {
      // Our own frames are not sniffed: this is the host's
      this->fan_cleaning_pending_ = false;
      this->fan_cleaned_("IKEA's MCU");
    } else if (cmd == CMD_START_MEASUREMENT) {
      // The CO2 sensor conditions for 24 s from here
      this->measuring_since_ms_ = millis();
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
  // SEN63C: PM x4, RH, T, CO2 (int16). SEN66: PM x4, RH, T, VOC index, NOx index, CO2 (uint16).
  const bool sen66 = cmd == CMD_READ_MEASURED_VALUES_SEN66;
  if (cmd != CMD_READ_MEASURED_VALUES_SEN63C && !sen66)
    return;
  // A poll just finished: the next one is ~10 s away
  this->co2_poll_seen_ = true;
  const size_t n_words = sen66 ? 9 : 7;
  uint16_t w[9];
  if (len != 1 + n_words * 3 || !this->words_(data + 1, n_words, w)) {
    if (this->bridge_active_ && !sen66)
      ESP_LOGW(TAG, "SEN66 bridge: the host got no valid answer (%s)",
               this->reply_ok_ ? "answer garbled on the bus" : "no SEN66 values yet");
    else
      ESP_LOGW(TAG, "Bad measured values frame (%u bytes)", (unsigned) len);
    this->frame_error_();
    return;
  }
  if (this->bridge_active_ && !sen66) {
    // Our own answer, read back from the bus: the values come from bridge_loop_
    ESP_LOGD(TAG, "SEN66 bridge: answered the host's read (CO2 %d ppm, %.2f °C)", static_cast<int16_t>(w[6]),
             static_cast<int16_t>(w[5]) / 200.0f);
    return;
  }
  if (sen66 != this->sen66_seen_ || !this->model_logged_) {
    ESP_LOGI(TAG, "Host reads a %s", sen66 ? "SEN66 (0x0300)" : "SEN63C (0x0471)");
    this->sen66_seen_ = sen66;
    this->model_logged_ = true;
    if (this->model_text_sensor_ != nullptr)
      this->model_text_sensor_->publish_state(sen66 ? "SEN66" : "SEN63C");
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
  this->last_humidity_ = w[4] == 0x7FFF ? NAN : static_cast<int16_t>(w[4]) / 100.0f;
  publish(this->humidity_sensor_, this->last_humidity_);
  this->last_temperature_ = w[5] == 0x7FFF ? NAN : static_cast<int16_t>(w[5]) / 200.0f;
  publish(this->temperature_sensor_, this->last_temperature_);
  if (sen66) {
    auto index = [](uint16_t v) { return v == 0x7FFF ? NAN : static_cast<int16_t>(v) / 10.0f; };
    publish(this->voc_index_sensor_, index(w[6]));
    publish(this->nox_index_sensor_, index(w[7]));
    publish(this->co2_sensor_, w[8] == 0xFFFF ? NAN : static_cast<float>(w[8]));
  } else {
    publish(this->co2_sensor_, w[6] == 0x7FFF ? NAN : static_cast<float>(static_cast<int16_t>(w[6])));
  }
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

uint8_t StarInjector::read_byte_(bool ack, Result &res) {
  uint8_t value = 0;
  // SDA released by write_byte_'s ACK or the previous read's ACK
  for (int bit = 0; bit < 8; bit++) {
    esp_rom_delay_us(HALF_US);
    gpio_set_level(this->scl_, 1);
    // The sensor may stretch the clock
    if (!this->wait_high_(this->scl_)) {
      res = Result::SCL_STUCK;
      return 0;
    }
    esp_rom_delay_us(HALF_US);
    value = (value << 1) | (gpio_get_level(this->sda_) ? 1 : 0);
    gpio_set_level(this->scl_, 0);
  }
  // ACK (low) for every byte but the last, NACK (released) on the last
  esp_rom_delay_us(1);
  gpio_set_level(this->sda_, ack ? 0 : 1);
  esp_rom_delay_us(HALF_US);
  gpio_set_level(this->scl_, 1);
  if (!this->wait_high_(this->scl_)) {
    res = Result::SCL_STUCK;
    return 0;
  }
  esp_rom_delay_us(HALF_US);
  gpio_set_level(this->scl_, 0);
  esp_rom_delay_us(1);
  gpio_set_level(this->sda_, 1);
  return value;
}

Result StarInjector::read_frame_(uint8_t *out, size_t len) {
  this->fail_byte_ = 0;
  for (int i = 0; i < 20; i++) {
    if (!gpio_get_level(this->sda_) || !gpio_get_level(this->scl_))
      return Result::BUS_BUSY;
    esp_rom_delay_us(5);
  }

  Result res = Result::OK;
  portENTER_CRITICAL(&this->lock_);
  if (!gpio_get_level(this->sda_) || !gpio_get_level(this->scl_)) {
    res = Result::BUS_BUSY;
  } else {
    gpio_set_level(this->sda_, 0);
    esp_rom_delay_us(HALF_US);
    gpio_set_level(this->scl_, 0);
    esp_rom_delay_us(HALF_US);
    // Address with the read bit. NACK: the sensor is still busy with the command.
    res = this->write_byte_((this->address_ << 1) | 1);
    for (size_t i = 0; i < len && res == Result::OK; i++)
      out[i] = this->read_byte_(i + 1 < len, res);
    if (res == Result::OK || res == Result::NACK)
      this->stop_();
  }
  gpio_set_level(this->sda_, 1);
  gpio_set_level(this->scl_, 1);
  REG_WRITE(GPIO_STATUS_W1TC_REG, this->sda_mask_);
  portEXIT_CRITICAL(&this->lock_);
  return res;
}

// ---------------------------------------------------------------- SEN66 bridge

void StarInjector::bridge_loop_(uint32_t now) {
  // Which sensor is fitted? Only a SEN66 needs the bridge; a SEN63C answers the host itself.
  if (this->detect_ == Detect::OTHER)
    return;
  if (this->detect_ != Detect::SEN66) {
    if (this->co2_phase_ != Co2Phase::NONE)
      return;
    if (this->detect_ == Detect::UNKNOWN) {
      if (now - this->detect_ms_ < DETECT_RETRY_MS && this->detect_ms_ != 0)
        return;
      if (micros() - this->last_edge_us_ < this->idle_time_ * 1000)
        return;
      uint8_t frame[3] = {static_cast<uint8_t>(this->address_ << 1), CMD_GET_PRODUCT_NAME >> 8,
                          CMD_GET_PRODUCT_NAME & 0xFF};
      const Result res = this->write_frame_(frame, sizeof(frame));
      if (res == Result::BUS_BUSY || res == Result::ARBITRATION_LOST)
        return;
      this->detect_ms_ = now;
      if (res == Result::OK)
        this->detect_ = Detect::READING;
      return;
    }
    // READING: 20 ms execution time
    if (now - this->detect_ms_ < 20)
      return;
    uint8_t buf[PRODUCT_NAME_LEN];
    const Result res = this->read_frame_(buf, sizeof(buf));
    if (res == Result::BUS_BUSY || res == Result::ARBITRATION_LOST)
      return;
    this->detect_ = Detect::UNKNOWN;
    this->detect_ms_ = now;
    if (res != Result::OK)
      return;
    char name[33] = {};
    size_t n = 0;
    for (size_t i = 0; i < PRODUCT_NAME_LEN; i += 3) {
      if (crc8(buf[i], buf[i + 1]) != buf[i + 2]) {
        ESP_LOGD(TAG, "Product name: bad CRC, trying again");
        return;
      }
      name[n++] = buf[i];
      name[n++] = buf[i + 1];
    }
    if (name[0] == '\0')
      return;
    if (strncmp(name, "SEN66", 5) == 0) {
      this->detect_ = Detect::SEN66;
      this->bridge_active_ = true;
      ESP_LOGI(TAG, "Sensor is a %s: answering the host's SEN63C reads for it", name);
    } else {
      this->detect_ = Detect::OTHER;
      ESP_LOGI(TAG, "Sensor is a %s: no bridge needed, values come from the host's reads", name);
      if (this->model_text_sensor_ != nullptr)
        this->model_text_sensor_->publish_state(name);
    }
    return;
  }

  // Too old to hand out
  if (this->reply_ok_ && now - this->bridge_reply_ms_ > BRIDGE_MAX_AGE_MS) {
    this->reply_ok_ = false;
    ESP_LOGW(TAG, "SEN66 bridge: no fresh values, the host gets none until the next read");
  }
  // No initial delay here: that one is for the offset write. The host should get values
  // from its first polls. The sensor is idle during a CO2 sequence and started again before
  // the next poll.
  if (this->co2_phase_ != Co2Phase::NONE) {
    this->bridge_reading_ = false;
    this->bridge_state_reading_ = false;
    return;
  }

  // VOC algorithm state: 4 words, the 8 state bytes
  if (this->bridge_state_reading_) {
    if (now - this->bridge_state_cmd_ms_ < IDLE_CMD_EXEC_MS)
      return;
    uint8_t buf[12];
    const Result res = this->read_frame_(buf, sizeof(buf));
    if (res == Result::BUS_BUSY || res == Result::ARBITRATION_LOST)
      return;
    this->bridge_state_reading_ = false;
    uint16_t w[4];
    // A reset in between: that state is the fresh one, not worth keeping
    if (res != Result::OK || !this->words_(buf, 4, w) || this->voc_restore_pending_) {
      ESP_LOGD(TAG, "VOC algorithm state not read, next try in 10 min");
      return;
    }
    for (size_t i = 0; i < 4; i++) {
      this->voc_state_[i * 2] = w[i] >> 8;
      this->voc_state_[i * 2 + 1] = w[i] & 0xFF;
    }
    this->voc_state_valid_ = true;
    this->voc_state_dirty_ = true;
    if (!this->voc_state_saved_once_ || now - this->voc_state_saved_ms_ >= VOC_STATE_SAVE_INTERVAL_MS) {
      this->save_voc_state_(true);
      ESP_LOGD(TAG, "VOC algorithm state saved to flash");
    }
    this->voc_learning_("backed up");
    return;
  }
  if (this->voc_state_read_due_) {
    if (micros() - this->last_edge_us_ < this->idle_time_ * 1000)
      return;
    uint8_t frame[3] = {static_cast<uint8_t>(this->address_ << 1), CMD_VOC_ALGORITHM_STATE >> 8,
                        CMD_VOC_ALGORITHM_STATE & 0xFF};
    const Result res = this->write_frame_(frame, sizeof(frame));
    if (res == Result::BUS_BUSY || res == Result::ARBITRATION_LOST)
      return;
    this->voc_state_read_due_ = false;
    this->voc_state_read_ms_ = now;
    this->voc_state_read_once_ = true;
    if (res == Result::OK) {
      this->bridge_state_cmd_ms_ = now;
      this->bridge_state_reading_ = true;
    }
    return;
  }

  if (this->bridge_reading_) {
    // Read Measured Values: 20 ms execution time
    if (now - this->bridge_cmd_ms_ < 20)
      return;
    uint8_t buf[SEN66_REPLY_LEN];
    const Result res = this->read_frame_(buf, sizeof(buf));
    if (res == Result::BUS_BUSY || res == Result::ARBITRATION_LOST)
      return;  // the host is talking: next loop
    this->bridge_reading_ = false;
    uint16_t w[9];
    if (res != Result::OK || !this->words_(buf, 9, w)) {
      this->bridge_failures_++;
      ESP_LOGW(TAG, "SEN66 bridge: reading the SEN66 failed (%s, %" PRIu32 " so far)",
               res == Result::OK ? "bad CRC" : (res == Result::NACK ? "not acknowledged" : "bus error"),
               this->bridge_failures_);
      return;
    }
    if (w[0] == 0xFFFF && w[5] == 0x7FFF) {
      // Not measuring (yet): every value at its upper limit
      ESP_LOGD(TAG, "SEN66 bridge: no values yet (sensor not measuring)");
      return;
    }

    // The SEN63C reply: the same first 6 words, then CO2 as int16 (unknown 0x7FFF instead of 0xFFFF)
    uint16_t out[7] = {w[0], w[1], w[2], w[3], w[4], w[5],
                       static_cast<uint16_t>(w[8] == 0xFFFF ? 0x7FFF : (w[8] > 0x7FFE ? 0x7FFE : w[8]))};
    uint8_t reply[SEN63C_REPLY_LEN];
    for (size_t i = 0; i < 7; i++) {
      reply[i * 3] = out[i] >> 8;
      reply[i * 3 + 1] = out[i] & 0xFF;
      reply[i * 3 + 2] = crc8(reply[i * 3], reply[i * 3 + 1]);
    }
    portENTER_CRITICAL(&this->lock_);
    for (size_t i = 0; i < SEN63C_REPLY_LEN; i++)
      this->reply_[i] = reply[i];
    this->reply_ok_ = true;
    portEXIT_CRITICAL(&this->lock_);
    this->bridge_reply_ms_ = now;
    if (!this->bridge_seen_ok_) {
      this->bridge_seen_ok_ = true;
      ESP_LOGI(TAG, "SEN66 bridge: reading the SEN66, answering the host's SEN63C reads");
      if (this->model_text_sensor_ != nullptr)
        this->model_text_sensor_->publish_state("SEN66 (bridged)");
    }
    this->bridge_publish_(w);
    // Now and then, also back up the VOC learning; not while a reset left it to be restored
    if (this->voc_backup_ && !this->voc_restore_pending_ &&
        (!this->voc_state_read_once_ || now - this->voc_state_read_ms_ >= VOC_STATE_READ_INTERVAL_MS))
      this->voc_state_read_due_ = true;
    return;
  }

  // Once per host poll, a few seconds after it; or on our own when the host doesn't poll
  const bool host_polling = this->host_polls_ != 0 && now - this->host_poll_ms_ < BRIDGE_MAX_AGE_MS;
  bool due;
  if (host_polling)
    due = this->bridge_read_for_poll_ != this->host_polls_ && now - this->host_poll_ms_ >= BRIDGE_READ_AFTER_POLL_MS;
  else
    due = now - this->bridge_last_read_ms_ >= BRIDGE_STANDALONE_INTERVAL_MS;
  if (!due || micros() - this->last_edge_us_ < this->idle_time_ * 1000)
    return;

  uint8_t frame[3] = {static_cast<uint8_t>(this->address_ << 1), CMD_READ_MEASURED_VALUES_SEN66 >> 8,
                      CMD_READ_MEASURED_VALUES_SEN66 & 0xFF};
  const Result res = this->write_frame_(frame, sizeof(frame));
  if (res == Result::BUS_BUSY || res == Result::ARBITRATION_LOST)
    return;
  this->bridge_read_for_poll_ = this->host_polls_;
  this->bridge_last_read_ms_ = now;
  if (res != Result::OK) {
    this->bridge_failures_++;
    ESP_LOGW(TAG, "SEN66 bridge: the sensor did not accept 0x0300 (%" PRIu32 " failures so far)",
             this->bridge_failures_);
    return;
  }
  this->bridge_cmd_ms_ = now;
  this->bridge_reading_ = true;
}

void StarInjector::bridge_publish_(const uint16_t *w) {
  auto publish = [](sensor::Sensor *s, float v) {
    if (s != nullptr)
      s->publish_state(v);
  };
  auto pm = [](uint16_t v) { return v == 0xFFFF ? NAN : v / 10.0f; };
  auto index = [](uint16_t v) { return v == 0x7FFF ? NAN : static_cast<int16_t>(v) / 10.0f; };
  publish(this->pm_1_0_sensor_, pm(w[0]));
  publish(this->pm_2_5_sensor_, pm(w[1]));
  publish(this->pm_4_0_sensor_, pm(w[2]));
  publish(this->pm_10_0_sensor_, pm(w[3]));
  this->last_humidity_ = w[4] == 0x7FFF ? NAN : static_cast<int16_t>(w[4]) / 100.0f;
  publish(this->humidity_sensor_, this->last_humidity_);
  this->last_temperature_ = w[5] == 0x7FFF ? NAN : static_cast<int16_t>(w[5]) / 200.0f;
  publish(this->temperature_sensor_, this->last_temperature_);
  publish(this->voc_index_sensor_, index(w[6]));
  publish(this->nox_index_sensor_, index(w[7]));
  publish(this->co2_sensor_, w[8] == 0xFFFF ? NAN : static_cast<float>(w[8]));
}

// ---------------------------------------------------------------- CO2 (idle-mode commands)

// Logs and reports a refusal. An unknown value (no poll yet) counts as out of range.
bool StarInjector::frc_conditions_ok_() {
  const float t = this->last_temperature_, rh = this->last_humidity_;
  if (std::isnan(t) || t <= CO2_FRC_MIN_TEMPERATURE) {
    ESP_LOGW(TAG, "CO2: forced recalibration refused: temperature %.1f °C, needs above %.0f °C", t,
             CO2_FRC_MIN_TEMPERATURE);
    this->co2_result_("FRC refused: temperature not above 10 °C");
    return false;
  }
  if (std::isnan(rh) || rh < CO2_FRC_MIN_HUMIDITY || rh > CO2_FRC_MAX_HUMIDITY) {
    ESP_LOGW(TAG, "CO2: forced recalibration refused: humidity %.1f %%, needs %.0f to %.0f %%", rh,
             CO2_FRC_MIN_HUMIDITY, CO2_FRC_MAX_HUMIDITY);
    this->co2_result_("FRC refused: humidity not 20 to 80 %");
    return false;
  }
  return true;
}

void StarInjector::request_co2_forced_recalibration(uint16_t reference_ppm) {
  // Refuse right away when the last reading is already out of range; checked again before the stop
  if (!std::isnan(this->last_temperature_) && !this->frc_conditions_ok_())
    return;
  this->frc_reference_ = reference_ppm;
  this->frc_pending_ = true;
  // FRC needs 3 min of measuring since the last start (boot, host reset, or our own restart)
  const uint32_t measuring = millis() - this->measuring_since_ms_;
  if (measuring < CO2_FRC_MIN_MEASURING_MS) {
    const uint32_t left_s = (CO2_FRC_MIN_MEASURING_MS - measuring + 999) / 1000;
    char msg[64];
    snprintf(msg, sizeof(msg), "waiting: sensor measuring for 3 min (%" PRIu32 ":%02" PRIu32 " left)", left_s / 60,
             left_s % 60);
    ESP_LOGI(TAG, "CO2 forced recalibration to %u ppm requested, runs in about %" PRIu32 " s", reference_ppm,
             left_s);
    this->co2_result_(msg);
  } else {
    ESP_LOGI(TAG, "CO2 forced recalibration to %u ppm requested", reference_ppm);
    this->co2_result_("waiting for the next poll");
  }
}

static bool tuning_in_range(const GasTuning &t, bool voc) {
  const int16_t *v = t.v;
  return v[0] >= 1 && v[0] <= 250 && v[1] >= 1 && v[1] <= 1000 && v[2] >= 1 && v[2] <= 1000 && v[3] >= 0 &&
         v[3] <= 3000 && (voc ? (v[4] >= 10 && v[4] <= 5000) : v[4] == 50) && v[5] >= 1 && v[5] <= 1000;
}

void StarInjector::set_voc_algorithm_tuning(int16_t index_offset, int16_t learning_time_offset_hours,
                                            int16_t learning_time_gain_hours, int16_t gating_max_duration_minutes,
                                            int16_t std_initial, int16_t gain_factor) {
  const GasTuning t{{index_offset, learning_time_offset_hours, learning_time_gain_hours, gating_max_duration_minutes,
                     std_initial, gain_factor}};
  if (!tuning_in_range(t, true)) {
    ESP_LOGW(TAG, "VOC tuning out of range, ignored");
    return;
  }
  this->voc_tuning_ = t;
}

void StarInjector::set_nox_algorithm_tuning(int16_t index_offset, int16_t learning_time_offset_hours,
                                            int16_t learning_time_gain_hours, int16_t gating_max_duration_minutes,
                                            int16_t gain_factor) {
  const GasTuning t{
      {index_offset, learning_time_offset_hours, learning_time_gain_hours, gating_max_duration_minutes, 50, gain_factor}};
  if (!tuning_in_range(t, false)) {
    ESP_LOGW(TAG, "NOx tuning out of range, ignored");
    return;
  }
  this->nox_tuning_ = t;
}

void StarInjector::reset_voc_learning() {
  this->voc_state_valid_ = false;
  this->voc_restore_pending_ = false;
  this->voc_set_state_after_ = false;
  this->voc_state_read_once_ = false;
  this->voc_state_read_due_ = false;
  if (this->voc_backup_ && this->bridge_)
    this->save_voc_state_(false);
  ESP_LOGI(TAG, "VOC backup cleared. To restart the learning, unplug the ALPSTUGA briefly");
  this->voc_learning_("backup cleared: unplug the ALPSTUGA briefly to restart learning");
}

void StarInjector::save_voc_state_(bool valid) {
  VocStateBackup b{};
  b.magic = valid ? VOC_STATE_MAGIC : 0;
  std::memcpy(b.state, this->voc_state_, sizeof(b.state));
  this->voc_pref_.save(&b);
  this->voc_state_saved_once_ = true;
  this->voc_state_saved_ms_ = millis();
  this->voc_state_dirty_ = false;
}

void StarInjector::voc_learning_(const char *msg) {
  if (this->voc_learning_text_sensor_ != nullptr)
    this->voc_learning_text_sensor_->publish_state(msg);
}

void StarInjector::on_shutdown() {
  // OTA or restart: keep the latest VOC learning
  if (this->voc_backup_ && this->bridge_ && this->voc_state_valid_ && this->voc_state_dirty_) {
    this->save_voc_state_(true);
    global_preferences->sync();
  }
}

void StarInjector::set_altitude_compensation(uint16_t metres) {
  if (metres > 3000) {
    ESP_LOGW(TAG, "Altitude %u m out of range (0 to 3000), ignored", metres);
    return;
  }
  if (metres == this->altitude_)
    return;
  this->altitude_ = metres;
  this->altitude_pending_ = true;
}

void StarInjector::set_ambient_pressure_compensation(float hpa) {
  if (std::isnan(hpa) || hpa < AMBIENT_PRESSURE_MIN_HPA || hpa > AMBIENT_PRESSURE_MAX_HPA) {
    ESP_LOGD(TAG, "Ambient pressure %.1f hPa ignored (700 to 1200 hPa)", hpa);
    return;
  }
  this->pressure_ = static_cast<uint16_t>(std::lround(hpa));
}

void StarInjector::fan_loop_(uint32_t now) {
  // fan_cleaned_() may have set fan_hour_ms_ after this loop's now
  now = millis();
  if (now - this->fan_hour_ms_ >= HOUR_MS) {
    this->fan_hour_ms_ += HOUR_MS;
    this->fan_hours_++;
    this->fan_pref_.save(&this->fan_hours_);
    if (this->fan_cleaning_hours_sensor_ != nullptr)
      this->fan_cleaning_hours_sensor_->publish_state(this->fan_hours_);
  }
  if (this->fan_interval_h_ != 0 && this->fan_hours_ >= this->fan_interval_h_ && !this->fan_cleaning_pending_) {
    ESP_LOGI(TAG, "Fan cleaning due: %" PRIu32 " operating hours since the last one (interval %" PRIu32 " h)",
             this->fan_hours_, this->fan_interval_h_);
    this->fan_cleaning_pending_ = true;
  }
}

// A cleaning ran, ours or the host's: count from zero again
void StarInjector::fan_cleaned_(const char *by) {
  ESP_LOGI(TAG, "Fan cleaning by %s, %" PRIu32 " operating hours after the last one", by, this->fan_hours_);
  this->fan_hours_ = 0;
  this->fan_hour_ms_ = millis();
  this->fan_cleaned_ms_ = this->fan_hour_ms_;
  this->fan_cleaned_once_ = true;
  this->fan_pref_.save(&this->fan_hours_);
  if (this->fan_cleaning_hours_sensor_ != nullptr)
    this->fan_cleaning_hours_sensor_->publish_state(0);
}

void StarInjector::start_fan_cleaning() {
  // A second press right after one: the fan is clean, and the host would miss another poll
  if (this->fan_cleaned_once_ && millis() - this->fan_cleaned_ms_ < 60000) {
    ESP_LOGI(TAG, "Fan cleaning: the last one was less than a minute ago, ignored");
    return;
  }
  if (this->fan_cleaning_pending_)
    return;
  this->fan_cleaning_pending_ = true;
  ESP_LOGI(TAG, "Fan cleaning requested: runs after the next poll, the host misses one poll");
}

// Set Ambient Pressure works while measuring: write it like our STAR slot, right after a poll
void StarInjector::pressure_loop_(uint32_t now) {
  if (this->pressure_ == 0 || this->pressure_ == this->pressure_applied_)
    return;
  if (this->co2_phase_ != Co2Phase::NONE || this->pending_ || now - this->pressure_retry_ms_ < PRESSURE_RETRY_MS)
    return;
  const bool after_poll = this->host_polls_ != 0 && now - this->host_poll_ms_ < 5000;
  const bool no_host = this->host_polls_ == 0 || now - this->host_poll_ms_ >= NO_TRAFFIC_TIMEOUT_MS;
  if (!after_poll && !no_host)
    return;
  if (micros() - this->last_edge_us_ < this->idle_time_ * 1000)
    return;
  const uint16_t arg = this->pressure_;
  if (!this->co2_send_(CMD_AMBIENT_PRESSURE, &arg, 1))
    return;
  if (this->co2_res_ == Result::OK) {
    ESP_LOGI(TAG, "CO2: ambient pressure %u hPa set", arg);
    this->pressure_applied_ = arg;
    this->pressure_retry_ms_ = 0;
  } else {
    ESP_LOGW(TAG, "CO2: setting the ambient pressure failed, trying again in 10 s");
    this->pressure_retry_ms_ = now;
  }
}

void StarInjector::request_co2_factory_reset() {
  this->factory_reset_pending_ = true;
  ESP_LOGI(TAG, "CO2 factory reset requested");
  this->co2_result_("waiting for the next poll");
}

void StarInjector::set_co2_automatic_self_calibration(bool enabled) {
  const int8_t want = enabled ? 1 : 0;
  if (want == this->asc_desired_)
    return;
  const int8_t before = this->asc_desired_;
  this->asc_desired_ = want;
  // The sensor starts with ASC on: nothing to write for "on" unless we turned it off
  if (!enabled || before == 0)
    this->asc_pending_ = true;
}

bool StarInjector::co2_pending_() const {
  const uint32_t measuring = millis() - this->measuring_since_ms_;
  if (measuring < CO2_CONDITIONING_MS)
    return false;
  if (this->factory_reset_pending_ || this->asc_pending_ || this->asc_read_pending_ || this->altitude_pending_ ||
      this->fan_cleaning_pending_ || this->voc_tuning_pending_() || this->nox_tuning_pending_() ||
      (this->bridge_active_ && this->voc_state_valid_ && this->voc_restore_pending_))
    return true;
  return this->frc_pending_ && measuring >= CO2_FRC_MIN_MEASURING_MS;
}

void StarInjector::co2_result_(const char *msg) {
  if (this->co2_last_result_text_sensor_ != nullptr)
    this->co2_last_result_text_sensor_->publish_state(msg);
}

bool StarInjector::co2_send_(uint16_t cmd, const uint16_t *args, size_t n_args) {
  uint8_t frame[1 + 2 + 6 * 3];
  size_t n = 0;
  frame[n++] = this->address_ << 1;
  frame[n++] = cmd >> 8;
  frame[n++] = cmd & 0xFF;
  for (size_t i = 0; i < n_args && i < 6; i++) {
    const uint8_t hi = args[i] >> 8, lo = args[i] & 0xFF;
    frame[n++] = hi;
    frame[n++] = lo;
    frame[n++] = crc8(hi, lo);
  }
  this->co2_res_ = this->write_frame_(frame, n);
  if ((this->co2_res_ == Result::BUS_BUSY || this->co2_res_ == Result::ARBITRATION_LOST) &&
      ++this->co2_tries_ < CO2_MAX_TRIES)
    return false;
  this->co2_tries_ = 0;
  return true;
}

bool StarInjector::co2_read_word_() {
  if (!this->co2_read_words_(1))
    return false;
  this->co2_word_ = this->co2_words_[0];
  return true;
}

bool StarInjector::co2_read_words_(size_t n) {
  uint8_t buf[4 * 3];
  if (n > 4)
    n = 4;
  this->co2_res_ = this->read_frame_(buf, n * 3);
  if ((this->co2_res_ == Result::BUS_BUSY || this->co2_res_ == Result::ARBITRATION_LOST) &&
      ++this->co2_tries_ < CO2_MAX_TRIES)
    return false;
  this->co2_tries_ = 0;
  if (this->co2_res_ == Result::OK && !this->words_(buf, n, this->co2_words_))
    this->co2_res_ = Result::BAD_CRC;
  return true;
}

// Picks the next command for this idle window; STARTING when none is left
void StarInjector::co2_next_(uint32_t now) {
  this->co2_phase_ms_ = now;
  this->co2_tries_ = 0;
  if (this->factory_reset_pending_) {
    this->co2_phase_ = Co2Phase::FACTORY_RESET;
  } else if (this->asc_pending_) {
    this->co2_phase_ = Co2Phase::ASC_SET;
  } else if (this->asc_read_pending_ || this->asc_read_with_next_) {
    this->co2_phase_ = Co2Phase::ASC_GET;
  } else if (this->frc_pending_ && now - this->measuring_since_ms_ >= CO2_FRC_MIN_MEASURING_MS) {
    this->co2_phase_ = Co2Phase::FRC;
  } else if (this->altitude_pending_) {
    this->co2_phase_ = Co2Phase::ALTITUDE_SET;
  } else if (this->voc_tuning_pending_() && !this->voc_restore_pending_ &&
             !this->voc_state_got_) {
    // Keep what it learned: read the state first, put it back after the tuning
    this->co2_phase_ = Co2Phase::VOC_STATE_GET;
  } else if (this->voc_tuning_pending_()) {
    this->co2_phase_ = Co2Phase::VOC_TUNING_SET;
  } else if (this->nox_tuning_pending_()) {
    this->co2_phase_ = Co2Phase::NOX_TUNING_SET;
  } else if (this->voc_state_set_pending_()) {
    this->co2_phase_ = Co2Phase::VOC_STATE_SET;
  } else if (this->fan_cleaning_pending_) {
    this->co2_phase_ = Co2Phase::FAN_CLEANING;
  } else {
    this->co2_phase_ = Co2Phase::STARTING;
  }
  this->co2_wait_ms_ = 0;
}

void StarInjector::co2_loop_(uint32_t now) {
  if (!this->started_)
    return;
  // Each phase first waits co2_wait_ms_ after co2_phase_ms_
  if (now - this->co2_phase_ms_ < this->co2_wait_ms_)
    return;

  switch (this->co2_phase_) {
    case Co2Phase::NONE:
      if (this->co2_pending_()) {
        this->co2_phase_ = Co2Phase::WAIT_POLL;
        this->co2_poll_seen_ = false;
        this->co2_phase_ms_ = now;
        this->co2_wait_ms_ = 0;
        ESP_LOGD(TAG, "CO2: waiting for the next host poll");
      }
      return;

    case Co2Phase::WAIT_POLL: {
      if (!this->co2_pending_()) {
        this->co2_phase_ = Co2Phase::NONE;
        return;
      }
      // Right after a poll, or with no host traffic at all for a while
      const bool quiet_host = now - this->co2_phase_ms_ >= NO_TRAFFIC_TIMEOUT_MS;
      if (!this->co2_poll_seen_ && !quiet_host)
        return;
      if (micros() - this->last_edge_us_ < this->idle_time_ * 1000)
        return;
      // The poll that just finished has the current values: refuse an FRC out of range before stopping
      if (this->frc_pending_ && !this->frc_conditions_ok_()) {
        this->frc_pending_ = false;
        if (!this->co2_pending_()) {
          this->co2_phase_ = Co2Phase::NONE;
          return;
        }
      }
      if (!this->co2_send_(CMD_STOP_MEASUREMENT, nullptr, 0))
        return;
      if (this->co2_res_ != Result::OK) {
        ESP_LOGW(TAG, "CO2: Stop Measurement failed (%s), trying again after the next poll",
                 this->co2_res_ == Result::NACK ? "not acknowledged" : "bus error");
        this->co2_poll_seen_ = false;
        this->co2_phase_ms_ = now;
        if (++this->co2_stop_failures_ >= CO2_MAX_STOP_FAILURES) {
          this->co2_stop_failures_ = 0;
          this->frc_pending_ = this->factory_reset_pending_ = this->asc_pending_ = this->asc_read_pending_ = false;
          this->altitude_pending_ = this->fan_cleaning_pending_ = this->voc_restore_pending_ = false;
          this->voc_tuning_applied_ = this->voc_tuning_;
          this->nox_tuning_applied_ = this->nox_tuning_;
          this->co2_phase_ = Co2Phase::NONE;
          this->co2_result_("failed: Stop Measurement not accepted");
        }
        return;
      }
      this->co2_stop_failures_ = 0;
      this->voc_state_got_ = false;
      this->voc_set_state_after_ = false;
      ESP_LOGD(TAG, "CO2: measurement stopped");
      this->co2_stopped_ms_ = now;
      this->co2_phase_ = Co2Phase::STOPPED;
      this->co2_phase_ms_ = now;
      this->co2_wait_ms_ = CO2_STOP_WAIT_MS;
      return;
    }

    case Co2Phase::STOPPED:
      this->co2_next_(now);
      return;

    case Co2Phase::FACTORY_RESET:
      if (!this->co2_send_(CMD_CO2_FACTORY_RESET, nullptr, 0))
        return;
      this->factory_reset_pending_ = false;
      if (this->co2_res_ == Result::OK) {
        ESP_LOGI(TAG, "CO2: factory reset done");
        this->co2_result_("factory reset done");
        // The reset also restored ASC to on
        if (this->asc_desired_ == 0)
          this->asc_pending_ = true;
        if (this->co2_asc_binary_sensor_ != nullptr)
          this->co2_asc_binary_sensor_->publish_state(true);
      } else {
        ESP_LOGW(TAG, "CO2: factory reset not accepted");
        this->co2_result_("factory reset failed");
      }
      // Wait for it to finish before the next command
      this->co2_next_(now);
      this->co2_wait_ms_ = CO2_FACTORY_RESET_EXEC_MS;
      return;

    case Co2Phase::ASC_SET: {
      const uint16_t arg = this->asc_desired_ == 0 ? 0x0000 : 0x0001;
      if (!this->co2_send_(CMD_CO2_AUTOMATIC_SELF_CALIBRATION, &arg, 1))
        return;
      this->asc_pending_ = false;
      if (this->co2_res_ != Result::OK) {
        ESP_LOGW(TAG, "CO2: setting automatic self-calibration not accepted");
        this->co2_result_("ASC setting failed");
        this->co2_next_(now);
        return;
      }
      // Read it back
      this->co2_phase_ = Co2Phase::ASC_GET;
      this->co2_phase_ms_ = now;
      this->co2_wait_ms_ = CO2_ASC_EXEC_MS;
      this->co2_tries_ = 0;
      return;
    }

    case Co2Phase::ASC_GET:
      // Get: the same command without arguments, then read padding + status
      if (!this->co2_send_(CMD_CO2_AUTOMATIC_SELF_CALIBRATION, nullptr, 0))
        return;
      this->asc_read_pending_ = this->asc_read_with_next_ = false;
      if (this->co2_res_ != Result::OK) {
        ESP_LOGW(TAG, "CO2: reading automatic self-calibration back failed");
        this->co2_next_(now);
        return;
      }
      this->co2_phase_ = Co2Phase::ASC_READ;
      this->co2_phase_ms_ = now;
      this->co2_wait_ms_ = CO2_ASC_EXEC_MS;
      this->co2_tries_ = 0;
      return;

    case Co2Phase::ASC_READ:
      if (!this->co2_read_word_())
        return;
      if (this->co2_res_ == Result::OK) {
        const bool on = (this->co2_word_ & 0xFF) != 0;
        ESP_LOGI(TAG, "CO2: automatic self-calibration is %s", on ? "on" : "off");
        this->co2_result_(on ? "ASC on" : "ASC off");
        if (this->co2_asc_binary_sensor_ != nullptr)
          this->co2_asc_binary_sensor_->publish_state(on);
      } else {
        ESP_LOGW(TAG, "CO2: reading automatic self-calibration back failed");
      }
      this->co2_next_(now);
      return;

    case Co2Phase::FRC: {
      const uint16_t arg = this->frc_reference_;
      if (!this->co2_send_(CMD_CO2_FORCED_RECALIBRATION, &arg, 1))
        return;
      if (this->co2_res_ != Result::OK) {
        this->frc_pending_ = false;
        ESP_LOGW(TAG, "CO2: forced recalibration not accepted");
        this->co2_result_("FRC failed: not accepted");
        this->co2_next_(now);
        return;
      }
      this->co2_phase_ = Co2Phase::FRC_READ;
      this->co2_phase_ms_ = now;
      this->co2_wait_ms_ = CO2_FRC_EXEC_MS;
      this->co2_tries_ = 0;
      return;
    }

    case Co2Phase::FRC_READ: {
      if (!this->co2_read_word_())
        return;
      this->frc_pending_ = false;
      if (this->co2_res_ != Result::OK) {
        ESP_LOGW(TAG, "CO2: reading the forced recalibration result failed");
        this->co2_result_("FRC result not readable");
      } else if (this->co2_word_ == 0xFFFF) {
        ESP_LOGW(TAG, "CO2: forced recalibration failed (0xFFFF)");
        this->co2_result_("FRC failed (sensor returned 0xFFFF)");
      } else {
        const int32_t correction = static_cast<int32_t>(this->co2_word_) - 0x8000;
        ESP_LOGI(TAG, "CO2: recalibrated to %u ppm, correction %" PRId32 " ppm", this->frc_reference_, correction);
        char msg[48];
        snprintf(msg, sizeof(msg), "FRC ok: %" PRId32 " ppm correction", correction);
        this->co2_result_(msg);
        if (this->co2_frc_correction_sensor_ != nullptr)
          this->co2_frc_correction_sensor_->publish_state(correction);
      }
      this->co2_next_(now);
      return;
    }

    case Co2Phase::ALTITUDE_SET: {
      const uint16_t arg = this->altitude_;
      if (!this->co2_send_(CMD_SENSOR_ALTITUDE, &arg, 1))
        return;
      this->altitude_pending_ = false;
      if (this->co2_res_ == Result::OK)
        ESP_LOGI(TAG, "CO2: altitude %u m set", arg);
      else
        ESP_LOGW(TAG, "CO2: setting the altitude not accepted");
      this->co2_next_(now);
      this->co2_wait_ms_ = IDLE_CMD_EXEC_MS;
      return;
    }

    case Co2Phase::VOC_STATE_GET:
      if (!this->co2_send_(CMD_VOC_ALGORITHM_STATE, nullptr, 0))
        return;
      this->voc_state_got_ = true;
      if (this->co2_res_ != Result::OK) {
        ESP_LOGW(TAG, "VOC: reading the algorithm state failed");
        this->co2_next_(now);
        return;
      }
      this->co2_phase_ = Co2Phase::VOC_STATE_READ;
      this->co2_phase_ms_ = now;
      this->co2_wait_ms_ = IDLE_CMD_EXEC_MS;
      this->co2_tries_ = 0;
      return;

    case Co2Phase::VOC_STATE_READ:
      if (!this->co2_read_words_(4))
        return;
      if (this->co2_res_ == Result::OK) {
        for (size_t i = 0; i < 4; i++) {
          this->voc_state_[i * 2] = this->co2_words_[i] >> 8;
          this->voc_state_[i * 2 + 1] = this->co2_words_[i] & 0xFF;
        }
        this->voc_state_valid_ = true;
        this->voc_state_dirty_ = true;
      } else {
        ESP_LOGW(TAG, "VOC: reading the algorithm state failed");
      }
      this->co2_next_(now);
      return;

    case Co2Phase::VOC_TUNING_SET:
    case Co2Phase::NOX_TUNING_SET: {
      const bool voc = this->co2_phase_ == Co2Phase::VOC_TUNING_SET;
      const GasTuning &t = voc ? this->voc_tuning_ : this->nox_tuning_;
      uint16_t args[6];
      for (size_t i = 0; i < 6; i++)
        args[i] = static_cast<uint16_t>(t.v[i]);
      if (!this->co2_send_(voc ? CMD_VOC_ALGORITHM_TUNING : CMD_NOX_ALGORITHM_TUNING, args, 6))
        return;
      // Applied or not, don't try again until the next reset or change
      (voc ? this->voc_tuning_applied_ : this->nox_tuning_applied_) = t;
      if (this->co2_res_ == Result::OK) {
        ESP_LOGI(TAG, "%s: tuning set (index offset %d, learning %d/%d h, gating %d min, std initial %d, gain %d)",
                 voc ? "VOC" : "NOx", t.v[0], t.v[1], t.v[2], t.v[3], t.v[4], t.v[5]);
        // The new tuning may restart the algorithm: put the learned state back
        if (voc && this->voc_state_valid_)
          this->voc_set_state_after_ = true;
      } else {
        ESP_LOGW(TAG, "%s: tuning not accepted", voc ? "VOC" : "NOx");
      }
      this->co2_next_(now);
      this->co2_wait_ms_ = IDLE_CMD_EXEC_MS;
      return;
    }

    case Co2Phase::VOC_STATE_SET: {
      uint16_t args[4];
      for (size_t i = 0; i < 4; i++)
        args[i] = (this->voc_state_[i * 2] << 8) | this->voc_state_[i * 2 + 1];
      if (!this->co2_send_(CMD_VOC_ALGORITHM_STATE, args, 4))
        return;
      const bool restore = this->voc_restore_pending_;
      this->voc_restore_pending_ = false;
      this->voc_set_state_after_ = false;
      if (this->co2_res_ == Result::OK) {
        // Applied when the measurement starts again
        ESP_LOGI(TAG, "VOC: algorithm state %s", restore ? "restored from the backup" : "kept across the tuning");
        if (restore)
          this->voc_learning_("restored after a sensor reset");
      } else {
        ESP_LOGW(TAG, "VOC: setting the algorithm state not accepted");
        if (restore)
          this->voc_learning_("restore failed, learning from scratch");
      }
      this->co2_next_(now);
      this->co2_wait_ms_ = IDLE_CMD_EXEC_MS;
      return;
    }

    case Co2Phase::FAN_CLEANING:
      if (!this->co2_send_(CMD_START_FAN_CLEANING, nullptr, 0))
        return;
      this->fan_cleaning_pending_ = false;
      this->co2_next_(now);
      if (this->co2_res_ == Result::OK) {
        this->fan_cleaned_("the XIAO: fan at full speed for 10 s");
        this->co2_wait_ms_ = FAN_CLEANING_MS;
      } else {
        // An automatic one tries again in an hour
        ESP_LOGW(TAG, "Fan cleaning not accepted");
        if (this->fan_interval_h_ != 0 && this->fan_hours_ >= this->fan_interval_h_)
          this->fan_hours_ = this->fan_interval_h_ - 1;
      }
      return;

    case Co2Phase::STARTING:
      if (!this->co2_send_(CMD_START_MEASUREMENT, nullptr, 0))
        return;
      if (this->co2_res_ != Result::OK) {
        // The host's next poll would fail; it resets the sensor then, which starts it again
        ESP_LOGE(TAG, "CO2: Start Measurement failed: %s", this->co2_res_ == Result::NACK ? "not acknowledged" : "bus error");
      } else {
        ESP_LOGD(TAG, "CO2: measurement started again, %" PRIu32 " ms after stopping", now - this->co2_stopped_ms_);
      }
      this->measuring_since_ms_ = now;
      this->co2_phase_ = Co2Phase::NONE;
      this->co2_phase_ms_ = now;
      this->co2_wait_ms_ = 0;
      // Stop/start keeps the STAR slots; rewrite ours anyway, it costs one frame
      this->request_write();
      return;
  }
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
    case Result::BAD_CRC:
      return "bad CRC";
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
  LOG_SENSOR("  ", "VOC index (SEN66)", this->voc_index_sensor_);
  LOG_SENSOR("  ", "NOx index (SEN66)", this->nox_index_sensor_);
  ESP_LOGCONFIG(TAG, "  SEN66 bridge: %s", this->bridge_ ? "on if the sensor is a SEN66" : "off");
  ESP_LOGCONFIG(TAG, "  CO2 automatic self-calibration: %s",
                this->asc_desired_ < 0 ? "not managed" : (this->asc_desired_ ? "on" : "off"));
  if (this->fan_interval_h_ != 0)
    ESP_LOGCONFIG(TAG, "  Fan cleaning: every %" PRIu32 " operating hours (%" PRIu32 " so far)", this->fan_interval_h_,
                  this->fan_hours_);
  else
    ESP_LOGCONFIG(TAG, "  Fan cleaning: only on request");
  if (this->altitude_ != ALTITUDE_UNSET)
    ESP_LOGCONFIG(TAG, "  Altitude compensation: %u m", this->altitude_);
  if (this->pressure_ != 0)
    ESP_LOGCONFIG(TAG, "  Ambient pressure compensation: %u hPa", this->pressure_);
  if (this->pressure_source_ != nullptr)
    ESP_LOGCONFIG(TAG, "  Ambient pressure from: %s", LOG_STR_ARG(this->pressure_source_->get_log_name()));
  if (this->bridge_) {
    const int16_t *v = this->voc_tuning_.v;
    ESP_LOGCONFIG(TAG, "  VOC tuning: %d, %d h, %d h, %d min, %d, %d%s", v[0], v[1], v[2], v[3], v[4], v[5],
                  this->voc_tuning_ == VOC_TUNING_DEFAULT ? " (default)" : "");
    v = this->nox_tuning_.v;
    ESP_LOGCONFIG(TAG, "  NOx tuning: %d, %d h, %d h, %d min, %d, %d%s", v[0], v[1], v[2], v[3], v[4], v[5],
                  this->nox_tuning_ == NOX_TUNING_DEFAULT ? " (default)" : "");
    ESP_LOGCONFIG(TAG, "  VOC state backup: %s", this->voc_backup_ ? (this->voc_state_valid_ ? "on, have one" : "on, none yet") : "off");
  }
}

}  // namespace esphome::star_injector
