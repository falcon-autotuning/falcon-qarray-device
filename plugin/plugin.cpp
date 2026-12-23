#include "falcon-qarray-device/Device.hpp"
#include <cjson/cJSON.h>
#include <instrument-data.h>
#include <instrument-log/inst_logging.h>
#include <instrument-plugin.h>
#include <plugin-api.h>

#include <cstdlib>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <pybind11/embed.h>
#include <string>
#include <vector>

namespace py = pybind11;

static const char PLUGIN_NAME[] = "QArraySimulator";

#define QARRAY_LOG_INFO(fmt, ...)                                              \
  LOG_INFO("Plugin", PLUGIN_NAME, fmt, ##__VA_ARGS__)
#define QARRAY_LOG_DEBUG(fmt, ...)                                             \
  LOG_DEBUG("Plugin", PLUGIN_NAME, fmt, ##__VA_ARGS__)
#define QARRAY_LOG_WARN(fmt, ...)                                              \
  LOG_WARN("Plugin", PLUGIN_NAME, fmt, ##__VA_ARGS__)
#define QARRAY_LOG_ERROR(fmt, ...)                                             \
  LOG_ERROR("Plugin", PLUGIN_NAME, fmt, ##__VA_ARGS__)

namespace {

struct GateScanConfig {
  std::string gate_name;
  size_t channel = 0;
  double min_v = 0.0;
  double max_v = 0.0;
  int resolution = 0;
  int axis = 0;
};

struct CachedScan {
  bool valid = false;
  size_t n_points = 0;
  size_t n_sensors = 0;
  std::vector<double> sensor_output;
  std::vector<double> differentiated_signal;
};

struct PluginState {
  std::mutex mutex;
  bool initialized = false;
  std::unique_ptr<py::scoped_interpreter> interp;
  std::unique_ptr<falcon::qarray::Device> device;
  std::string config_path;
  std::vector<std::string> gate_names;
  char instrument_name[PLUGIN_MAX_STRING_LEN] = {0};
  std::deque<GateScanConfig> scan_history;
  CachedScan cached_scan;
  int64_t bins = 1;
};

static PluginState g_plugin_state;

std::string get_gate_name_for_channel(size_t channel_index) {
  // 1-based channel index
  if (channel_index == 0 || channel_index > g_plugin_state.gate_names.size()) {
    return "";
  }
  return g_plugin_state.gate_names[channel_index - 1];
}

} // namespace

extern "C" {

INSTRUMENT_PLUGIN_API PluginMetadata plugin_get_metadata(void) {
  PluginMetadata meta = {};
  meta.api_version = INSTRUMENT_PLUGIN_API_VERSION;
  std::strncpy(meta.name, "QArraySimulator", sizeof(meta.name) - 1);
  std::strncpy(meta.version, "1.0.0", sizeof(meta.version) - 1);
  std::strncpy(meta.protocol_type, "QArray", sizeof(meta.protocol_type) - 1);
  std::strncpy(meta.description,
               "QArray quantum dot simulation instrument plugin",
               sizeof(meta.description) - 1);
  return meta;
}

INSTRUMENT_PLUGIN_API uint8_t plugin_initialize(const PluginConfig *config) {
  std::scoped_lock lock(g_plugin_state.mutex);

  if (config != nullptr) {
    std::strncpy(g_plugin_state.instrument_name, config->instrument_name,
                 sizeof(g_plugin_state.instrument_name) - 1);
  }

  // Parse config_path from custom JSON if present, or custom string directly
  std::string cfg_path = "tests/config/test-qarray-device.yml";
  if (config != nullptr && config->custom[0] != '\0') {
    cJSON *json = cJSON_Parse(config->custom);
    if (json != nullptr) {
      cJSON *item = cJSON_GetObjectItem(json, "config_path");
      if (item != nullptr && (cJSON_IsString(item) != 0) &&
          item->valuestring != nullptr) {
        cfg_path = item->valuestring;
      }
      cJSON_Delete(json);
    } else {
      // If not JSON, use custom string directly
      cfg_path = config->custom;
    }
  }

  try {
    // Dynamically promote the libpython symbols already linked into this
    // process to RTLD_GLOBAL, so Python C-extensions (like math.so) can resolve
    // PyFloat_Type etc. without crashing.
    Dl_info dlinfo;
    if (dladdr(reinterpret_cast<void *>(&Py_Initialize), &dlinfo) &&
        dlinfo.dli_fname) {
      dlopen(dlinfo.dli_fname, RTLD_NOW | RTLD_GLOBAL | RTLD_NOLOAD);
    }

    if (Py_IsInitialized() == 0) {
      g_plugin_state.interp = std::make_unique<py::scoped_interpreter>();
    }

    g_plugin_state.config_path = cfg_path;
    QARRAY_LOG_INFO("Initializing QArray device with config '%s'...",
                    cfg_path.c_str());
    g_plugin_state.device = std::make_unique<falcon::qarray::Device>(cfg_path);
    g_plugin_state.gate_names = g_plugin_state.device->gate_names();
    g_plugin_state.scan_history.clear();
    g_plugin_state.cached_scan = {};
    g_plugin_state.bins = 1;
    g_plugin_state.initialized = true;

    QARRAY_LOG_INFO(
        "QArray plugin initialized with config '%s', %zu gates found",
        cfg_path.c_str(), g_plugin_state.gate_names.size());
    return 0;
  } catch (const py::error_already_set &e) {
    QARRAY_LOG_ERROR("Python exception during QArray device init: %s",
                     e.what());
    return 1;
  } catch (const std::exception &e) {
    QARRAY_LOG_ERROR("Failed to initialize QArray device: %s", e.what());
    return 1;
  } catch (...) {
    QARRAY_LOG_ERROR("Unknown exception during QArray device init");
    return 1;
  }
}

static uint8_t execute_scan_internal(const PluginCommand *cmd,
                                     bool differential, PluginResponse *resp) {
  if (g_plugin_state.scan_history.empty()) {
    QARRAY_LOG_ERROR("Scan requested but no scan configuration set");
    return 1;
  }

  uint8_t p_count = cmd ? param_storage_count(cmd->params) : 0;
  auto get_cmd_param = [&](const char *name) -> const Variable * {
    for (uint8_t i = 0; i < p_count; i++) {
      const Variable *var = param_storage_get(cmd->params, i);
      if (var && std::strncmp(var->name, name, PLUGIN_MAX_STRING_LEN) == 0) {
        return var;
      }
    }
    return nullptr;
  };

  int64_t ch = 0;
  if (const Variable *v_channel = get_cmd_param("source")) {
    ch = v_channel->value.i64_val;
  } else if (const Variable *v_channel2 = get_cmd_param("channel")) {
    ch = v_channel2->value.i64_val;
  }

  const char *scan_verb = differential ? "DIFFERENTIAL_SCAN" : "SCAN";

  if (!g_plugin_state.cached_scan.valid) {
    auto store_cache =
        [](size_t n_points, bool has_sensor, std::vector<double> sens_out,
           const std::vector<int> &sens_shape, std::vector<double> diff_sig) {
          auto &cache = g_plugin_state.cached_scan;
          cache = {};
          cache.valid = true;
          cache.n_points = n_points;
          if (has_sensor && !sens_out.empty()) {
            if (n_points > 0 && sens_out.size() % n_points == 0) {
              cache.n_sensors = sens_out.size() / n_points;
            } else if (!sens_shape.empty() && sens_shape.back() > 0) {
              cache.n_sensors = static_cast<size_t>(sens_shape.back());
            } else {
              cache.n_sensors = 1;
            }
            cache.sensor_output = std::move(sens_out);
            cache.differentiated_signal = std::move(diff_sig);
          }
        };

    if (g_plugin_state.scan_history.size() == 1) {
      // 1D scan on a single gate
      const auto &cfg = g_plugin_state.scan_history.back();
      auto result = g_plugin_state.device->scan_1d(
          cfg.gate_name, {cfg.min_v, cfg.max_v}, cfg.resolution);
      store_cache(static_cast<size_t>(cfg.resolution), result.has_sensor,
                  std::move(result.sensor_output), result.sensor_output_shape,
                  std::move(result.differentiated_signal));
    } else {
      const GateScanConfig *x_cfg = nullptr;
      const GateScanConfig *y_cfg = nullptr;
      for (const auto &cfg : g_plugin_state.scan_history) {
        if (cfg.axis == 0 && !x_cfg) {
          x_cfg = &cfg;
        } else if (cfg.axis == 1 && !y_cfg) {
          y_cfg = &cfg;
        }
      }

      if (x_cfg && y_cfg) {
        // 2D Scan across 2 orthogonal axes (axis 0 and axis 1)
        int res = x_cfg->resolution;
        auto result = g_plugin_state.device->scan_2d(
            x_cfg->gate_name, y_cfg->gate_name, {x_cfg->min_v, x_cfg->max_v},
            {y_cfg->min_v, y_cfg->max_v}, res);
        store_cache(static_cast<size_t>(res) * static_cast<size_t>(res),
                    result.has_sensor, std::move(result.sensor_output),
                    result.sensor_output_shape,
                    std::move(result.differentiated_signal));
      } else {
        // Ray Scan: vary all configured gates simultaneously along the same
        // axis
        std::map<std::string, double> start_map;
        std::map<std::string, double> end_map;
        int res = 0;
        for (const auto &cfg : g_plugin_state.scan_history) {
          start_map[cfg.gate_name] = cfg.min_v;
          end_map[cfg.gate_name] = cfg.max_v;
          if (cfg.resolution > 0) {
            res = cfg.resolution;
          }
        }
        auto result = g_plugin_state.device->scan_ray(start_map, end_map, res);
        store_cache(static_cast<size_t>(res), result.has_sensor,
                    std::move(result.sensor_output), result.sensor_output_shape,
                    std::move(result.differentiated_signal));
      }
    }
  }

  const auto &cache = g_plugin_state.cached_scan;
  const std::vector<double> &source =
      (differential && !cache.differentiated_signal.empty())
          ? cache.differentiated_signal
          : cache.sensor_output;

  std::vector<double> stream_data;
  size_t sensor_idx = 0;
  if (cache.n_sensors == 0 || source.empty()) {
    stream_data.assign(cache.n_points, 0.0);
  } else {
    size_t n_gates = g_plugin_state.gate_names.size();
    if (ch > 0 && static_cast<size_t>(ch) > n_gates) {
      sensor_idx = static_cast<size_t>(ch) - n_gates - 1;
      if (sensor_idx >= cache.n_sensors) {
        QARRAY_LOG_ERROR("Getter channel %ld maps to sensor index %zu, but "
                         "device has %zu sensor(s)",
                         ch, sensor_idx, cache.n_sensors);
        return 1;
      }
    }
    if (cache.n_sensors == 1) {
      stream_data = source;
    } else {
      stream_data.resize(cache.n_points);
      for (size_t i = 0; i < cache.n_points; ++i) {
        stream_data[i] = source[i * cache.n_sensors + sensor_idx];
      }
    }
  }

  QARRAY_LOG_DEBUG("%s ch=%ld -> sensor_idx=%zu/%zu, %zu samples", scan_verb,
                   ch, sensor_idx, cache.n_sensors, stream_data.size());

  const char *buf_id =
      data_manager_create_buffer("qarray", scan_verb, INST_DATA_FLOAT64,
                                 stream_data.size(), stream_data.data());
  if (!buf_id) {
    QARRAY_LOG_ERROR("Failed to create data buffer for %s", scan_verb);
    return 1;
  }

  Variable out = {};
  out.type = PARAM_TYPE_BUFFER;
  std::strncpy(out.name, "output_stream", PLUGIN_MAX_STRING_LEN - 1);
  std::strncpy(out.value.str_val, buf_id, PLUGIN_MAX_STRING_LEN - 1);
  plugin_response_push(resp, &out);
  return 0;
}

INSTRUMENT_PLUGIN_API uint8_t plugin_execute_command(const PluginCommand *cmd,
                                                     PluginResponse *resp) {
  std::lock_guard<std::mutex> lock(g_plugin_state.mutex);

  if (!g_plugin_state.initialized || !g_plugin_state.device) {
    QARRAY_LOG_ERROR("Plugin executed while not initialized");
    return 1;
  }

  uint8_t p_count = param_storage_count(cmd->params);

  // Helper lambda to find param by name
  auto get_param = [&](const char *name) -> const Variable * {
    for (uint8_t i = 0; i < p_count; i++) {
      const Variable *var = param_storage_get(cmd->params, i);
      if (var && std::strncmp(var->name, name, PLUGIN_MAX_STRING_LEN) == 0) {
        return var;
      }
    }
    return nullptr;
  };

  if (std::strcmp(cmd->command, "SET_VOLTAGE") == 0) {
    const Variable *v_channel = get_param("source");
    if (!v_channel) {
      v_channel = get_param("channel");
    }
    const Variable *v_volt = get_param("voltage");
    if (!v_channel || !v_volt) {
      QARRAY_LOG_ERROR(
          "SET_VOLTAGE missing channel (source) or voltage parameter");
      return 1;
    }
    int64_t ch = v_channel->value.i64_val;
    double volt = v_volt->value.d_val;
    std::string gate = get_gate_name_for_channel(static_cast<size_t>(ch));
    if (gate.empty()) {
      QARRAY_LOG_ERROR("Channel %ld out of bounds for gate list", ch);
      return 1;
    }
    g_plugin_state.device->set_voltage(gate, volt);
    g_plugin_state.cached_scan.valid = false;
    QARRAY_LOG_DEBUG("SET_VOLTAGE gate %s (channel %ld) = %f", gate.c_str(), ch,
                     volt);
    return 0;
  }

  if (std::strcmp(cmd->command, "GET_VOLTAGE") == 0) {
    const Variable *v_channel = get_param("source");
    if (!v_channel) {
      v_channel = get_param("channel");
    }
    if (!v_channel) {
      QARRAY_LOG_ERROR("GET_VOLTAGE missing channel (source) parameter");
      return 1;
    }
    int64_t ch = v_channel->value.i64_val;
    std::string gate = get_gate_name_for_channel(static_cast<size_t>(ch));
    double volt = 0.0;
    if (gate.empty()) {
      if (ch < 1 || ch > 16) {
        QARRAY_LOG_ERROR("Channel %ld out of bounds for gate list", ch);
        return 1;
      }
      QARRAY_LOG_DEBUG("GET_VOLTAGE unmapped channel %ld, returning 0.0", ch);
    } else {
      auto volts = g_plugin_state.device->voltages();
      volt = volts.count(gate) ? volts.at(gate) : 0.0;
    }

    Variable out = {};
    out.type = PARAM_TYPE_DOUBLE;
    std::strncpy(out.name, "voltage", PLUGIN_MAX_STRING_LEN - 1);
    out.value.d_val = volt;
    plugin_response_push(resp, &out);
    return 0;
  }

  if (std::strcmp(cmd->command, "CONFIGURE_SCAN") == 0) {
    const Variable *v_channel = get_param("source");
    if (!v_channel) {
      v_channel = get_param("channel");
    }
    const Variable *v_min = get_param("min");
    const Variable *v_max = get_param("max");
    const Variable *v_res = get_param("resolution");
    const Variable *v_axis = get_param("axis");

    if (!v_channel || !v_min || !v_max || !v_res) {
      QARRAY_LOG_ERROR("CONFIGURE_SCAN missing required parameters");
      return 1;
    }

    int64_t ch = v_channel->value.i64_val;
    std::string gate = get_gate_name_for_channel(static_cast<size_t>(ch));
    if (gate.empty()) {
      QARRAY_LOG_ERROR("Channel %ld out of bounds for gate list", ch);
      return 1;
    }

    GateScanConfig cfg;
    cfg.gate_name = gate;
    cfg.channel = static_cast<size_t>(ch);
    cfg.min_v = v_min->value.d_val;
    cfg.max_v = v_max->value.d_val;
    cfg.resolution = static_cast<int>(v_res->value.i64_val);
    cfg.axis = v_axis ? static_cast<int>(v_axis->value.i64_val) : 0;

    bool updated = false;
    for (auto &existing : g_plugin_state.scan_history) {
      if (existing.gate_name == gate) {
        existing = cfg;
        updated = true;
        break;
      }
    }
    if (!updated) {
      if (g_plugin_state.scan_history.size() >= 16) {
        g_plugin_state.scan_history.pop_front();
      }
      g_plugin_state.scan_history.push_back(cfg);
    }
    g_plugin_state.cached_scan.valid = false;
    QARRAY_LOG_INFO("CONFIGURE_SCAN for %s (ch %ld): [%f, %f], res=%d, axis=%d "
                    "(history size=%zu)",
                    gate.c_str(), ch, cfg.min_v, cfg.max_v, cfg.resolution,
                    cfg.axis, g_plugin_state.scan_history.size());
    return 0;
  }

  if (std::strcmp(cmd->command, "DIFFERENTIAL_SCAN") == 0) {
    return execute_scan_internal(cmd, /*differential=*/true, resp);
  }

  if (std::strcmp(cmd->command, "SCAN") == 0) {
    return execute_scan_internal(cmd, /*differential=*/false, resp);
  }

  if (std::strcmp(cmd->command, "SET_BINS") == 0) {
    const Variable *v_res = get_param("resolution");
    if (!v_res && p_count > 0) {
      v_res = param_storage_get(cmd->params, 0);
    }
    if (!v_res || v_res->value.i64_val <= 0) {
      QARRAY_LOG_ERROR("SET_BINS missing positive resolution parameter");
      return 1;
    }
    g_plugin_state.bins = v_res->value.i64_val;
    return 0;
  }

  if (std::strcmp(cmd->command, "GET_BINS") == 0) {
    Variable out = {};
    out.type = PARAM_TYPE_INT64;
    std::strncpy(out.name, "resolution", PLUGIN_MAX_STRING_LEN - 1);
    out.value.i64_val = g_plugin_state.bins;
    plugin_response_push(resp, &out);
    return 0;
  }

  if (std::strcmp(cmd->command, "RESET") == 0) {
    if (g_plugin_state.device) {
      for (const auto &gate : g_plugin_state.gate_names) {
        g_plugin_state.device->set_voltage(gate, 0.0);
      }
    }
    g_plugin_state.scan_history.clear();
    g_plugin_state.cached_scan = {};
    return 0;
  }

  QARRAY_LOG_WARN("Unknown command: %s", cmd->command);
  return 1;
}

INSTRUMENT_PLUGIN_API void plugin_shutdown(void) {
  std::scoped_lock lock(g_plugin_state.mutex);
  g_plugin_state.scan_history.clear();
  g_plugin_state.cached_scan = {};
  g_plugin_state.device.reset();
  g_plugin_state.interp.reset();
  g_plugin_state.initialized = false;
  QARRAY_LOG_INFO("QArray plugin shutdown complete");
}

} // extern "C"
