#include "DeviceScenario.hpp"
#include "falcon-qarray-device/Device.hpp"
#include <plplot/plplot.h>
#include <pybind11/embed.h>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace py = pybind11;

// ============================================================
// Plot helpers
// ============================================================

static void plot_line(const fs::path &filename, const std::vector<double> &x,
                      const std::vector<double> &y, const std::string &title,
                      const std::string &xlabel, const std::string &ylabel) {

  if (x.size() != y.size() || x.empty()) {
    throw std::runtime_error("Invalid data dimensions for line plot");
  }

  auto [xmin_it, xmax_it] = std::minmax_element(x.begin(), x.end());

  auto [ymin_it, ymax_it] = std::minmax_element(y.begin(), y.end());

  double xmin = *xmin_it;
  double xmax = *xmax_it;
  double ymin = *ymin_it;
  double ymax = *ymax_it;

  if (xmin == xmax) {
    xmin -= 0.5;
    xmax += 0.5;
  }

  if (ymin == ymax) {
    ymin -= 0.5;
    ymax += 0.5;
  }

  const double padding = 0.05 * (ymax - ymin);

  ymin -= padding;
  ymax += padding;

  plsdev("svg");
  plsfnam(filename.string().c_str());

  plinit();

  plenv(xmin, xmax, ymin, ymax, 0, 0);

  pllab(xlabel.c_str(), ylabel.c_str(), title.c_str());

  plline(static_cast<PLINT>(x.size()), x.data(), y.data());

  plend();
}

static void plot_heatmap(const fs::path &filename,
                         const std::vector<double> &data, int resolution,
                         double xmin, double xmax, double ymin, double ymax,
                         const std::string &title) {

  const size_t expected = static_cast<size_t>(resolution) * resolution;

  if (data.size() != expected) {
    throw std::runtime_error("Unexpected heatmap data size");
  }

  std::vector<std::vector<PLFLT>> matrix(resolution,
                                         std::vector<PLFLT>(resolution));

  for (int y = 0; y < resolution; ++y) {
    for (int x = 0; x < resolution; ++x) {

      matrix[y][x] = static_cast<PLFLT>(data[(y * resolution) + x]);
    }
  }

  std::vector<PLFLT *> rows;

  rows.reserve(resolution);

  for (auto &row : matrix) {
    rows.push_back(row.data());
  }

  auto [min_it, max_it] = std::minmax_element(data.begin(), data.end());

  double zmin = *min_it;
  double zmax = *max_it;

  if (zmin == zmax) {
    zmax = zmin + 1.0;
  }

  plsdev("svg");
  plsfnam(filename.string().c_str());

  plinit();

  plenv(xmin, xmax, ymin, ymax, 0, 0);

  pllab("P1 (V)", "P2 (V)", title.c_str());

  plimage(rows.data(), resolution, resolution, xmin, xmax, ymin, ymax, zmin,
          zmax, xmin, xmax, ymin, ymax);

  plend();
}

// ============================================================
// Scan examples
// ============================================================

static void run_examples(falcon::qarray::Device &device,
                         const fs::path &output_directory,
                         const std::string &scenario_name,
                         double sensor_voltage,
                         std::pair<double, double> sweep_range) {

  fs::create_directories(output_directory);

  device.set_voltage("S1", sensor_voltage);

  const double v_min = sweep_range.first;
  const double v_max = sweep_range.second;

  // ----------------------------------------------------------
  // 1D scan
  // ----------------------------------------------------------

  constexpr int resolution_1d = 400;

  auto scan_1d = device.scan_1d("P1", sweep_range, resolution_1d);

  if (!scan_1d.has_sensor) {
    throw std::runtime_error("Expected charge sensor output");
  }

  std::vector<double> x_1d(resolution_1d);

  for (int i = 0; i < resolution_1d; ++i) {

    x_1d[i] = v_min +
              ((v_max - v_min) * static_cast<double>(i) / (resolution_1d - 1));
  }

  plot_line(output_directory / "scan_1d.svg", x_1d, scan_1d.sensor_output,
            scenario_name + " 1D Scan", "P1 voltage (V)", "Sensor output");

  plot_line(output_directory / "scan_1d_gradient.svg", x_1d,
            scan_1d.differentiated_signal, scenario_name + " 1D Gradient",
            "P1 voltage (V)", "dI/dV");

  // ----------------------------------------------------------
  // 2D charge stability diagram
  // ----------------------------------------------------------

  constexpr int resolution_2d = 100;

  auto scan_2d =
      device.scan_2d("P1", "P2", sweep_range, sweep_range, resolution_2d);

  if (!scan_2d.has_sensor) {
    throw std::runtime_error("Expected charge sensor output");
  }

  plot_heatmap(output_directory / "stability_diagram.svg",
               scan_2d.differentiated_signal, resolution_2d, v_min, v_max,
               v_min, v_max, scenario_name + " Charge Stability Diagram");

  // ----------------------------------------------------------
  // Ray scan
  // ----------------------------------------------------------

  constexpr int resolution_ray = 400;

  auto ray = device.scan_ray(
      {
          {"P1", v_min},
          {"P2", v_min},
      },
      {
          {"P1", v_max},
          {"P2", v_max},
      },
      resolution_ray);

  if (!ray.has_sensor) {
    throw std::runtime_error("Expected charge sensor output");
  }

  std::vector<double> t(resolution_ray);

  for (int i = 0; i < resolution_ray; ++i) {

    t[i] = static_cast<double>(i) / (resolution_ray - 1);
  }

  plot_line(output_directory / "scan_ray.svg", t, ray.sensor_output,
            scenario_name + " Ray Scan", "Ray progress", "Sensor output");

  plot_line(output_directory / "scan_ray_gradient.svg", t,
            ray.differentiated_signal, scenario_name + " Ray Gradient",
            "Ray progress", "dI/dt");
}

int main(int argc, char **argv) {

  try {

    py::scoped_interpreter interpreter{};

    const fs::path output_root =
        argc > 1 ? fs::path(argv[1]) : fs::path("plots");

    fs::create_directories(output_root);

    const fs::path config_directory = output_root / "configs";

    for (const auto &scenario : falcon::qarray::examples::scenarios) {

      const auto config_path = falcon::qarray::examples::make_config(
          config_directory, scenario.carrier);

      falcon::qarray::Device device(config_path);

      run_examples(device, output_root / scenario.name, scenario.name,
                   scenario.sensor_voltage, scenario.sweep_range);

      std::cout << "Generated scenario: " << scenario.name << '\n';
    }

    std::cout << "\nPlots written to: " << fs::absolute(output_root) << '\n';

    return 0;

  } catch (const std::exception &e) {

    std::cerr << "Visualization failed: " << e.what() << '\n';

    return 1;
  }
}
