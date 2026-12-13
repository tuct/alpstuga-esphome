#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>

namespace esphome::star_injector {

enum class Result : uint8_t { NONE, OK, BUS_BUSY, ARBITRATION_LOST, NACK, SCL_STUCK, SDA_STUCK, BAD_CRC };

// CO2 commands only run in idle mode: stop the host's measurement right after a poll,
// run them, start it again, all before the next poll (~10 s later)
enum class Co2Phase : uint8_t { NONE, WAIT_POLL, STOPPED, FACTORY_RESET, ASC_SET, ASC_GET, ASC_READ, FRC, FRC_READ, STARTING };

// One sniffed transaction: the address byte, then the data bytes
static constexpr size_t SNIFF_MAX_BYTES = 48;
static constexpr size_t SNIFF_RING = 8;
// SEN63C Read Measured Values reply: 7 words with CRC
static constexpr size_t SEN63C_REPLY_LEN = 21;
struct SniffedTxn {
  uint8_t len;
  uint8_t data[SNIFF_MAX_BYTES];
  uint64_t nack;  // bit i: byte i was not acknowledged (SDA high on the 9th clock)
};

/// Sits on an I2C bus that another MCU owns (the ALPSTUGA's MG24 and its SEN63C).
/// - Sniffs the host's traffic: measured values (SEN63C 0x0471, SEN66 0x0300), STAR writes (0x60B2),
///   resets (0xD304).
/// - Writes one STAR slot (0x60B2) after the host's traffic has been quiet for idle_time.
/// - On request, runs the CO2 commands that need idle mode (forced recalibration, ASC,
///   CO2 factory reset) in the gap between two host polls.
/// Pins stay released (high-Z) except during our own frames.
class StarInjector : public Component {
 public:
  void set_sda_pin(InternalGPIOPin *pin) { this->sda_pin_ = pin; }
  void set_scl_pin(InternalGPIOPin *pin) { this->scl_pin_ = pin; }
  void set_address(uint8_t address) { this->address_ = address; }
  void set_offset(float celsius) { this->offset_ = celsius; }
  void set_slope(float slope) { this->slope_ = slope; }
  void set_time_constant(uint32_t seconds) { this->time_constant_ = seconds > 0xFFFF ? 0xFFFF : seconds; }
  void set_slot(uint8_t slot) { this->slot_ = slot; }
  void set_initial_delay(uint32_t ms) { this->initial_delay_ = ms; }
  void set_rewrite_interval(uint32_t ms) { this->rewrite_interval_ = ms; }
  void set_idle_time(uint32_t ms) { this->idle_time_ = ms; }
  void set_log_traffic(bool log) { this->log_traffic_ = log; }
  /// A SEN66 in place of the SEN63C: read it with 0x0300 and answer the host's SEN63C reads (0x0471)
  void set_sen66_bridge(bool bridge) { this->bridge_ = bridge; }

  void set_pm_1_0_sensor(sensor::Sensor *s) { this->pm_1_0_sensor_ = s; }
  void set_pm_2_5_sensor(sensor::Sensor *s) { this->pm_2_5_sensor_ = s; }
  void set_pm_4_0_sensor(sensor::Sensor *s) { this->pm_4_0_sensor_ = s; }
  void set_pm_10_0_sensor(sensor::Sensor *s) { this->pm_10_0_sensor_ = s; }
  void set_humidity_sensor(sensor::Sensor *s) { this->humidity_sensor_ = s; }
  void set_temperature_sensor(sensor::Sensor *s) { this->temperature_sensor_ = s; }
  void set_co2_sensor(sensor::Sensor *s) { this->co2_sensor_ = s; }
  void set_voc_index_sensor(sensor::Sensor *s) { this->voc_index_sensor_ = s; }
  void set_nox_index_sensor(sensor::Sensor *s) { this->nox_index_sensor_ = s; }
  void set_model_text_sensor(text_sensor::TextSensor *s) { this->model_text_sensor_ = s; }
  void set_host_offset_sensor(uint8_t slot, sensor::Sensor *s) {
    if (slot < 5)
      this->host_offset_sensors_[slot] = s;
  }
  void set_host_resets_sensor(sensor::Sensor *s) { this->host_resets_sensor_ = s; }
  void set_frame_errors_sensor(sensor::Sensor *s) { this->frame_errors_sensor_ = s; }
  void set_bus_transactions_sensor(sensor::Sensor *s) { this->bus_transactions_sensor_ = s; }
  void set_writes_sensor(sensor::Sensor *s) { this->writes_sensor_ = s; }
  void set_written_offset_sensor(sensor::Sensor *s) { this->written_offset_sensor_ = s; }
  void set_write_failures_sensor(sensor::Sensor *s) { this->write_failures_sensor_ = s; }
  void set_last_result_text_sensor(text_sensor::TextSensor *s) { this->last_result_text_sensor_ = s; }
  void set_co2_frc_correction_sensor(sensor::Sensor *s) { this->co2_frc_correction_sensor_ = s; }
  void set_co2_asc_binary_sensor(binary_sensor::BinarySensor *s) { this->co2_asc_binary_sensor_ = s; }
  void set_co2_last_result_text_sensor(text_sensor::TextSensor *s) { this->co2_last_result_text_sensor_ = s; }

  /// Queue a write for the next quiet window (after the initial delay).
  void request_write();

  /// Forced CO2 recalibration to this reference [ppm], after the next host poll. Persistent in the sensor.
  /// Waits until the sensor has measured for 3 min since boot or the last host reset.
  void request_co2_forced_recalibration(uint16_t reference_ppm);
  /// CO2 factory reset: erases the FRC and ASC history and the CO2 settings.
  void request_co2_factory_reset();
  /// CO2 automatic self-calibration. Volatile in the sensor: re-applied after every host reset
  /// while disabled. Until this is called the setting is left alone.
  void set_co2_automatic_self_calibration(bool enabled);
  /// Read the ASC setting from the sensor at the next poll (also done once after boot).
  void request_co2_automatic_self_calibration_read() { this->asc_read_pending_ = true; }

  uint32_t get_write_count() const { return this->write_count_; }
  uint32_t get_fail_count() const { return this->fail_count_; }
  const char *get_last_result() const;

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

 protected:
  static void gpio_intr(StarInjector *arg);
  void capture_isr_();
  void push_txn_isr_(const uint8_t *data, uint8_t len, uint64_t nack);

  void drain_sniffer_();
  void decode_(const uint8_t *data, size_t len, uint64_t nack);
  bool words_(const uint8_t *data, size_t n_words, uint16_t *out);
  void frame_error_();

  void try_write_(uint32_t now);
  void publish_write_state_();
  Result write_frame_(const uint8_t *data, size_t len);
  Result write_byte_(uint8_t value);
  Result read_frame_(uint8_t *out, size_t len);
  uint8_t read_byte_(bool ack, Result &res);

  bool co2_pending_() const;
  bool frc_conditions_ok_();
  void co2_loop_(uint32_t now);
  /// Sends a command with optional argument words. Bus busy / arbitration lost: false, retry later.
  /// Anything else ends the attempt; the outcome is in co2_res_.
  bool co2_send_(uint16_t cmd, const uint16_t *args, size_t n_args);
  /// Reads one word (2 bytes + CRC) into co2_word_. Same retry rule as co2_send_.
  bool co2_read_word_();
  void co2_next_(uint32_t now);
  void co2_result_(const char *msg);

  void bridge_loop_(uint32_t now);
  void bridge_publish_(const uint16_t *w);
  void stop_();
  bool wait_high_(gpio_num_t pin);

  InternalGPIOPin *sda_pin_{nullptr};
  InternalGPIOPin *scl_pin_{nullptr};
  gpio_num_t sda_{GPIO_NUM_NC};
  gpio_num_t scl_{GPIO_NUM_NC};
  uint32_t sda_mask_{0};
  uint32_t scl_mask_{0};
  uint8_t address_{0x6B};
  float offset_{0.0f};
  float slope_{0.0f};
  uint16_t time_constant_{0};
  uint8_t slot_{2};
  uint32_t initial_delay_{30000};
  uint32_t rewrite_interval_{3600000};
  uint32_t idle_time_{300};
  bool log_traffic_{false};
  bool bridge_{false};
  // Set once the sensor reports "SEN66": only then the bridge answers for it
  volatile bool bridge_active_{false};

  sensor::Sensor *pm_1_0_sensor_{nullptr};
  sensor::Sensor *pm_2_5_sensor_{nullptr};
  sensor::Sensor *pm_4_0_sensor_{nullptr};
  sensor::Sensor *pm_10_0_sensor_{nullptr};
  sensor::Sensor *humidity_sensor_{nullptr};
  sensor::Sensor *temperature_sensor_{nullptr};
  sensor::Sensor *co2_sensor_{nullptr};
  sensor::Sensor *voc_index_sensor_{nullptr};
  sensor::Sensor *nox_index_sensor_{nullptr};
  text_sensor::TextSensor *model_text_sensor_{nullptr};
  sensor::Sensor *host_offset_sensors_[5]{};
  sensor::Sensor *host_resets_sensor_{nullptr};
  sensor::Sensor *frame_errors_sensor_{nullptr};
  sensor::Sensor *bus_transactions_sensor_{nullptr};
  sensor::Sensor *writes_sensor_{nullptr};
  sensor::Sensor *written_offset_sensor_{nullptr};
  sensor::Sensor *write_failures_sensor_{nullptr};
  text_sensor::TextSensor *last_result_text_sensor_{nullptr};
  sensor::Sensor *co2_frc_correction_sensor_{nullptr};
  binary_sensor::BinarySensor *co2_asc_binary_sensor_{nullptr};
  text_sensor::TextSensor *co2_last_result_text_sensor_{nullptr};

  // CO2 state (loop only)
  bool frc_pending_{false};
  uint16_t frc_reference_{0};
  bool factory_reset_pending_{false};
  bool asc_pending_{false};
  bool asc_read_pending_{false};
  bool asc_read_with_next_{false};  // read ASC too when a CO2 sequence runs anyway
  int8_t asc_desired_{-1};  // -1: not managed, 0: off, 1: on
  bool co2_poll_seen_{false};
  Co2Phase co2_phase_{Co2Phase::NONE};
  uint32_t co2_phase_ms_{0};
  uint32_t co2_stopped_ms_{0};
  uint32_t co2_wait_ms_{0};
  uint16_t co2_tries_{0};
  uint8_t co2_stop_failures_{0};
  Result co2_res_{Result::NONE};
  uint16_t co2_word_{0};
  uint32_t measuring_since_ms_{0};

  // Injector state (loop only)
  bool started_{false};
  bool pending_{false};
  uint32_t pending_since_{0};
  uint32_t txns_at_request_{0};
  uint32_t last_ok_ms_{0};
  uint32_t write_count_{0};
  uint32_t fail_count_{0};
  uint8_t fail_byte_{0};
  Result last_result_{Result::NONE};

  // Decoder state (loop only)
  bool sen66_seen_{false};
  float last_temperature_{NAN};
  float last_humidity_{NAN};
  bool model_logged_{false};
  uint16_t last_cmd_{0};
  uint32_t host_resets_{0};
  uint32_t frame_errors_{0};
  uint32_t dropped_reported_{0};
  uint32_t txns_published_{0};
  uint32_t txns_published_ms_{0};
  uint32_t nacked_reads_{0};

  // SEN66 bridge (loop only, except the reply buffer)
  uint32_t host_polls_{0};
  uint32_t host_poll_ms_{0};
  uint32_t bridge_read_for_poll_{0};
  uint32_t bridge_cmd_ms_{0};
  uint32_t bridge_reply_ms_{0};
  uint32_t bridge_last_read_ms_{0};
  uint32_t bridge_failures_{0};
  bool bridge_reading_{false};
  enum class Detect : uint8_t { UNKNOWN, READING, SEN66, OTHER } detect_{Detect::UNKNOWN};
  uint32_t detect_ms_{0};
  bool bridge_seen_ok_{false};

  // Read by the interrupt, updated by the loop with the interrupt held off
  uint8_t reply_[SEN63C_REPLY_LEN]{};
  volatile bool reply_ok_{false};
  // Set by the interrupt: the last host write was the SEN63C read command
  volatile bool host_read_armed_{false};
  volatile uint32_t answered_{0};

  // Sniffer state, written by the START interrupt
  volatile uint32_t last_edge_us_{0};
  volatile uint32_t txn_count_{0};
  SniffedTxn ring_[SNIFF_RING]{};
  volatile uint8_t ring_head_{0};
  volatile uint8_t ring_tail_{0};
  volatile uint32_t dropped_{0};

  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
};

}  // namespace esphome::star_injector
