#include "../examples/DeviceScenario.hpp"
#include "falcon-qarray-device/Device.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace examples = falcon::qarray::examples;

constexpr int RESOLUTION = 400;

constexpr double ZERO_NOISE = 0.0;
constexpr double LOW_NOISE = 0.01;
constexpr double HIGH_NOISE = 0.20;

constexpr int REPEATS = 8;

// ------------------------------------------------------------
// Numerical helpers
// ------------------------------------------------------------

bool all_finite(const std::vector<double> &values) {

  return std::all_of(values.begin(), values.end(),
                     [](double value) { return std::isfinite(value); });
}

double rms_difference(const std::vector<double> &a,
                      const std::vector<double> &b) {

  if (a.size() != b.size() || a.empty()) {
    throw std::invalid_argument(
        "RMS comparison requires equal nonempty arrays");
  }

  double sum = 0.0;

  for (std::size_t i = 0; i < a.size(); ++i) {
    const double difference = a[i] - b[i];
    sum += difference * difference;
  }

  return std::sqrt(sum / static_cast<double>(a.size()));
}

// ------------------------------------------------------------
// Fixture
// ------------------------------------------------------------

class DeviceNoiseTests : public ::testing::Test {
protected:
  fs::path config_directory_;

  void SetUp() override {
    config_directory_ =
        fs::temp_directory_path() / "falcon-qarray-device-noise-tests";

    fs::create_directories(config_directory_);
  }

  std::string make_noise_config(const std::string &carrier, double amplitude) {

    return examples::make_config(config_directory_, carrier, amplitude);
  }

  std::vector<double> scan_sensor(falcon::qarray::Device &device) {

    const auto result = device.scan_1d("P1", {0.0, 1.0}, RESOLUTION);

    EXPECT_TRUE(result.has_sensor);
    EXPECT_EQ(result.sensor_output.size(),
              static_cast<std::size_t>(RESOLUTION));

    EXPECT_TRUE(all_finite(result.sensor_output));

    return result.sensor_output;
  }

  double repeated_scan_noise(falcon::qarray::Device &device) {

    const auto reference = scan_sensor(device);

    double total_rms = 0.0;

    for (int i = 0; i < REPEATS; ++i) {
      const auto measurement = scan_sensor(device);

      total_rms += rms_difference(reference, measurement);
    }

    return total_rms / REPEATS;
  }
};

// ------------------------------------------------------------
// Zero noise produces deterministic measurements
// ------------------------------------------------------------

TEST_F(DeviceNoiseTests, ZeroNoiseIsDeterministic) {

  const auto config = make_noise_config("electrons", ZERO_NOISE);

  falcon::qarray::Device device(config);

  device.set_voltage("S1", 0.1);

  const auto reference = scan_sensor(device);

  for (int i = 0; i < REPEATS; ++i) {

    const auto measurement = scan_sensor(device);

    ASSERT_EQ(reference.size(), measurement.size());

    for (std::size_t j = 0; j < reference.size(); ++j) {
      EXPECT_DOUBLE_EQ(reference[j], measurement[j])
          << "Unexpected noise at sample " << j << " during repetition " << i;
    }
  }
}

// ------------------------------------------------------------
// Nonzero noise produces stochastic measurements
// ------------------------------------------------------------

TEST_F(DeviceNoiseTests, NonzeroNoiseChangesMeasurements) {

  const auto config = make_noise_config("electrons", HIGH_NOISE);

  falcon::qarray::Device device(config);

  device.set_voltage("S1", 0.1);

  const double noise = repeated_scan_noise(device);

  EXPECT_GT(noise, 1e-6) << "Nonzero configured noise produced "
                            "effectively identical measurements";
}

// ------------------------------------------------------------
// Increasing noise amplitude increases measured noise
// ------------------------------------------------------------

TEST_F(DeviceNoiseTests, NoiseAmplitudeControlsNoiseStrength) {

  const auto low_config = make_noise_config("electrons", LOW_NOISE);

  falcon::qarray::Device low_device(low_config);

  low_device.set_voltage("S1", 0.1);

  const double low_rms = repeated_scan_noise(low_device);

  const auto high_config = make_noise_config("electrons", HIGH_NOISE);

  falcon::qarray::Device high_device(high_config);

  high_device.set_voltage("S1", 0.1);

  const double high_rms = repeated_scan_noise(high_device);

  EXPECT_GT(low_rms, 0.0);

  EXPECT_GT(high_rms, low_rms * 3.0)
      << "Increasing noise amplitude did not "
         "substantially increase measured noise"
      << "\nLow RMS: " << low_rms << "\nHigh RMS: " << high_rms;
}

// ------------------------------------------------------------
// Zero noise does not eliminate physical sensor response
// ------------------------------------------------------------

TEST_F(DeviceNoiseTests, ZeroNoisePreservesSensorResponse) {

  const auto config = make_noise_config("electrons", ZERO_NOISE);

  falcon::qarray::Device device(config);

  device.set_voltage("S1", 0.1);

  const auto signal = scan_sensor(device);

  const auto [minimum, maximum] =
      std::minmax_element(signal.begin(), signal.end());

  EXPECT_GT(*maximum - *minimum, 0.1) << "Disabling noise unexpectedly removed "
                                         "the physical sensor response";
}

// ------------------------------------------------------------
// Invalid noise amplitudes are rejected
// ------------------------------------------------------------

TEST_F(DeviceNoiseTests, NegativeNoiseAmplitudeIsRejected) {

  EXPECT_THROW(make_noise_config("electrons", -0.1), std::invalid_argument);
}

} // namespace
