#pragma once

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <string>
#include <utility>

namespace falcon::qarray::examples {

namespace fs = std::filesystem;

inline std::string make_config(const fs::path &directory,
                               const std::string &carrier,
                               double noise_amplitude = 0.0) {
  if (carrier != "electrons" && carrier != "holes") {
    throw std::invalid_argument("Unsupported charge carrier");
  }
  if (!std::isfinite(noise_amplitude) || noise_amplitude < 0.0) {
    throw std::invalid_argument(
        "Noise amplitude must be finite and nonnegative");
  }

  fs::create_directories(directory);

  const fs::path path = directory / ("device_" + carrier + ".yaml");

  std::ofstream file(path);

  if (!file) {
    throw std::runtime_error("Failed to create configuration: " +
                             path.string());
  }

  file << R"yaml(
n_dots: 2

gate_names:
  - P1
  - P2
  - S1

sensor_config:
  S1: true

capacitances:
  Cdd:
    - [187.5, 12.5]
    - [12.5, 187.5]

  Cgd:
    - [76.9, 19.2, 0.0]
    - [19.2, 76.9, 0.0]

  Cds:
    - [5.3, 5.9]

  Cgs:
    - [0.0, 0.0, 76.9]

physical_parameters:
  charge_carrier: )yaml";

  file << carrier;

  file << R"yaml(
  temperature: 0.1
  coulomb_peak_width: 0.0005
  noise_amplitude: )yaml";

  file << std::setprecision(17) << noise_amplitude;

  file << R"yaml(
  charging_energy: 0.013
)yaml";

  file.flush();

  if (!file) {
    throw std::runtime_error("Failed to write device configuration");
  }

  return path.string();
}

struct Scenario {
  std::string name;
  std::string carrier;
  double sensor_voltage;
  std::pair<double, double> sweep_range;
  bool expected_transitions;
};

inline const Scenario scenarios[] = {
    {
        "electrons_positive",
        "electrons",
        0.1,
        {0.0, 1.0},
        true,
    },
    {
        "electrons_negative",
        "electrons",
        -0.1,
        {-1.0, 0.0},
        false,
    },
    {
        "holes_positive",
        "holes",
        0.1,
        {0.0, 1.0},
        false,
    },
    {
        "holes_negative",
        "holes",
        -0.1,
        {-1.0, 0.0},
        true,
    },
};

} // namespace falcon::qarray::examples
