#include "falcon-qarray-device/embedded_bundle.h"
#include <cmocka.h>
#include <isa-test-utils.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

ISA_TEST_UTILS_EXPORT Path *path_new(const char *initial_path);

#define ISA_PATH "../../../isa/isa/qarray.yml"
#define PLUGIN_OBJ "libqarray_plugin.so"

static const char *kInstrumentName = "QARRAY";

typedef struct {
  EnvLocations env;
  Path *config_path;
  Path *plugin_path;

  const char *scenario_name;
  const char *device_config_source;
} TestContext;

static int global_group_setup(void **state) {
  TestContext *ctx = calloc(1, sizeof(TestContext));
  if (!ctx) {
    return -1;
  }
  ctx->scenario_name = "single_sensor";
  ctx->device_config_source = TEST_DEVICE_CONFIG_PATH;

  ctx->env =
      prepare_environment("__API_REF__", ISA_PATH, "__DEVICE_CONFIG_PATH__",
                          TEST_DEVICE_CONFIG_PATH, NULL);

  ctx->config_path = path_clone(ctx->env.config_dir);
  path_push(ctx->config_path, "tests");
  path_push(ctx->config_path, "config");
  path_push(ctx->config_path, "my-qarray.yml");

  ctx->plugin_path = path_new(BUILD_PLUGIN_PATH);

  *state = ctx;
  return 0;
}

static int global_group_teardown(void **state) {
  TestContext *ctx = (TestContext *)*state;
  if (!ctx) {
    return 0;
  }
  cleanup_environment(&ctx->env);
  path_free(ctx->config_path);
  path_free(ctx->plugin_path);
  free(ctx);
  *state = NULL;
  return 0;
}

static int test_setup_server_fixture(void **state) {

  TestContext *ctx = (TestContext *)*state;

  assert_non_null(ctx);

  fprintf(stderr,
          "\nStarting QARRAY integration fixture\n"
          "  Scenario: %s\n"
          "  Device configuration: %s\n",
          ctx->scenario_name, ctx->device_config_source);

  start_server(TEST_LOG_TRACE);

  start_instrument(ctx->config_path, ctx->plugin_path, TEST_LOG_TRACE);

  return 0;
}

static int test_teardown_server_fixture(void **state) {
  (void)state;
  stop_instrument(kInstrumentName);
  stop_server();
  sleep(1);
  return 0;
}

static void test_startup(void **state) {
  (void)state;
  char *status = instrument_status(kInstrumentName);
  assert_non_null((void *)status);
  assert_string_not_equal(status, "");
  printf("%s status:\n%s\n", kInstrumentName, status);
  free(status);
}

static void test_set_and_get_voltage(void **state) {
  (void)state;
  const char *script =
      "function main(ctx)\n"
      "  ctx:log(\"Setting channel 1 voltage to 0.42V\")\n"
      "  local c1 = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"SET_VOLTAGE\",\n"
      "    channel_group = \"source\",\n"
      "    channel = 1,\n"
      "  })\n"
      "  ctx:call(c1, 0.42)\n"
      "  local c2 = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"GET_VOLTAGE\",\n"
      "    channel_group = \"source\",\n"
      "    channel = 1,\n"
      "  })\n"
      "  local res = ctx:call(c2)\n"
      "  ctx:log(string.format(\"Measured voltage: %f\", res[1]:value()))\n"
      "  assert(math.abs(res[1]:value() - 0.42) < 1e-4, \"Voltage mismatch\")\n"
      "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  assert_string_equal(output->status, "success");

  free_result(output);
  map_free(map);
}

static void test_scan_1d(void **state) {
  (void)state;
  const char *script =
      "function main(ctx)\n"
      "  ctx:log(\"Configuring and performing 1D scan on channel 1\")\n"
      "  local cfg = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"CONFIGURE_SCAN\",\n"
      "    channel_group = \"source\",\n"
      "    channel = 1,\n"
      "  })\n"
      "  ctx:call(cfg, -0.5, 0.5, 51, 0)\n"
      "  local scan = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"SCAN\",\n"
      "    channel_group = \"source\",\n"
      "    channel = 1,\n"
      "  })\n"
      "  local res = ctx:call(scan)\n"
      "  ctx:log(\"SCAN finished\")\n"
      "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  assert_string_equal(output->status, "success");
  assert_true(output->step_count >= 2);

  bool found_scan = false;
  for (int i = 0; i < output->step_count; i++) {
    if (strcmp(output->steps[i].verb, "SCAN") == 0) {
      found_scan = true;
      assert_int_equal(output->steps[i].return_count, 1);
      assert_int_equal(output->steps[i].returns[0].type, VAL_TYPE_BUFFER);
      assert_int_equal(output->steps[i].returns[0].value.buf_val.element_count,
                       51);
      break;
    }
  }
  assert_true(found_scan);

  free_result(output);
  map_free(map);
}

static void test_differential_scan_ray(void **state) {
  (void)state;
  const char *script =
      "function main(ctx)\n"
      "  ctx:log(\"Configuring 2-gate ray scan on channels 1 and 2\")\n"
      "  local cfg1 = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"CONFIGURE_SCAN\",\n"
      "    channel_group = \"source\",\n"
      "    channel = 1,\n"
      "  })\n"
      "  ctx:call(cfg1, -0.2, 0.2, 51, 0)\n"
      "  local cfg2 = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"CONFIGURE_SCAN\",\n"
      "    channel_group = \"source\",\n"
      "    channel = 2,\n"
      "  })\n"
      "  ctx:call(cfg2, -0.1, 0.1, 51, 0)\n"
      "  local diff_scan = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"DIFFERENTIAL_SCAN\",\n"
      "    group = \"source\",\n"
      "    channel = 1,\n"
      "  })\n"
      "  local res = ctx:call(diff_scan)\n"
      "  ctx:log(\"DIFFERENTIAL_SCAN ray finished\")\n"
      "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  assert_string_equal(output->status, "success");
  assert_true(output->step_count >= 3);

  bool found_scan = false;
  for (int i = 0; i < output->step_count; i++) {
    if (strcmp(output->steps[i].verb, "DIFFERENTIAL_SCAN") == 0) {
      found_scan = true;
      assert_int_equal(output->steps[i].return_count, 1);
      assert_int_equal(output->steps[i].returns[0].type, VAL_TYPE_BUFFER);
      assert_int_equal(output->steps[i].returns[0].value.buf_val.element_count,
                       51);
      break;
    }
  }
  assert_true(found_scan);

  free_result(output);
  map_free(map);
}

static void test_scan_2d(void **state) {
  (void)state;
  const char *script = "function main(ctx)\n"
                       "  ctx:log(\"Configuring 2D scan across channels 1 "
                       "(axis 0) and 2 (axis 1)\")\n"
                       "  local cfg1 = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"CONFIGURE_SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 1,\n"
                       "  })\n"
                       "  ctx:call(cfg1, -0.3, 0.3, 20, 0)\n"
                       "  local cfg2 = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"CONFIGURE_SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 2,\n"
                       "  })\n"
                       "  ctx:call(cfg2, -0.3, 0.3, 20, 1)\n"
                       "  local diff_scan = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"DIFFERENTIAL_SCAN\",\n"
                       "    group = \"source\",\n"
                       "    channel = 1,\n"
                       "  })\n"
                       "  local res = ctx:call(diff_scan)\n"
                       "  ctx:log(\"DIFFERENTIAL_SCAN 2D finished\")\n"
                       "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  assert_string_equal(output->status, "success");
  assert_true(output->step_count >= 3);

  bool found_scan = false;
  for (int i = 0; i < output->step_count; i++) {
    if (strcmp(output->steps[i].verb, "DIFFERENTIAL_SCAN") == 0) {
      found_scan = true;
      assert_int_equal(output->steps[i].return_count, 1);
      assert_int_equal(output->steps[i].returns[0].type, VAL_TYPE_BUFFER);
      assert_int_equal(output->steps[i].returns[0].value.buf_val.element_count,
                       400);
      break;
    }
  }
  assert_true(found_scan);

  free_result(output);
  map_free(map);
}

static void test_get_and_set_bins(void **state) {
  (void)state;
  const char *script = "function main(ctx)\n"
                       "  local set_bins = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"SET_BINS\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 1,\n"
                       "  })\n"
                       "  ctx:call(set_bins, 20)\n"
                       "  local get_bins = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"GET_BINS\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 1,\n"
                       "  })\n"
                       "  ctx:call(get_bins)\n"
                       "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  assert_string_equal(output->status, "success");
  assert_true(output->step_count >= 2);

  bool found_get_bins = false;
  for (int i = 0; i < output->step_count; i++) {
    if (strcmp(output->steps[i].verb, "GET_BINS") == 0) {
      found_get_bins = true;
      assert_int_equal(output->steps[i].return_count, 1);
      assert_int_equal(output->steps[i].returns[0].type, VAL_TYPE_INT64);
      assert_int_equal(output->steps[i].returns[0].value.i_val, 20);
      break;
    }
  }
  assert_true(found_get_bins);

  free_result(output);
  map_free(map);
}

static int multi_sensor_group_setup(void **state) {
  TestContext *ctx = calloc(1, sizeof(TestContext));
  if (!ctx) {
    return -1;
  }
  ctx->scenario_name = "multi_sensor";
  ctx->device_config_source = TEST_MULTI_SENSOR_CONFIG_PATH;

  ctx->env =
      prepare_environment("__API_REF__", ISA_PATH, "__DEVICE_CONFIG_PATH__",
                          TEST_MULTI_SENSOR_CONFIG_PATH, NULL);

  ctx->config_path = path_clone(ctx->env.config_dir);
  path_push(ctx->config_path, "tests");
  path_push(ctx->config_path, "config");
  path_push(ctx->config_path, "my-qarray.yml");

  ctx->plugin_path = path_new(BUILD_PLUGIN_PATH);

  *state = ctx;
  return 0;
}

static bool buffers_equal_f64(const buffer *a, const buffer *b, double tol) {
  if (!a || !b || a->element_count != b->element_count) {
    return false;
  }
  const double *da = (const double *)a->data;
  const double *db = (const double *)b->data;
  for (int i = 0; i < a->element_count; i++) {
    if (fabs(da[i] - db[i]) > tol) {
      return false;
    }
  }
  return true;
}

static void test_multi_sensor_separate_traces(void **state) {
  (void)state;
  /* Device has 5 gates (P1..P3, S1, S2) and 2 sensors -> getter channels 6 and
   * 7 */
  const char *script = "function main(ctx)\n"
                       "  local cfg = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"CONFIGURE_SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 1,\n"
                       "  })\n"
                       "  ctx:call(cfg, -0.5, 0.5, 25, 0)\n"
                       "  local s0 = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"DIFFERENTIAL_SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 6,\n"
                       "  })\n"
                       "  local s1 = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"DIFFERENTIAL_SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 7,\n"
                       "  })\n"
                       "  ctx:call(s0)\n"
                       "  ctx:call(s1)\n"
                       "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  assert_string_equal(output->status, "success");

  const buffer *traces[2] = {NULL, NULL};
  int scan_count = 0;
  for (int i = 0; i < output->step_count && scan_count < 2; i++) {
    if (strcmp(output->steps[i].verb, "DIFFERENTIAL_SCAN") == 0) {
      assert_int_equal(output->steps[i].return_count, 1);
      assert_int_equal(output->steps[i].returns[0].type, VAL_TYPE_BUFFER);
      assert_int_equal(output->steps[i].returns[0].value.buf_val.element_count,
                       25);
      traces[scan_count] =
          read_buffer(output->steps[i].returns[0].value.buf_val.buffer_id);
      assert_non_null(traces[scan_count]);
      scan_count++;
    }
  }
  assert_int_equal(scan_count, 2);
  assert_false(buffers_equal_f64(traces[0], traces[1], 1e-12));

  free_buffer(traces[0]);
  free_buffer(traces[1]);
  free_result(output);
  map_free(map);
}

static void test_multi_sensor_3gate_ray(void **state) {
  (void)state;
  const char *script =
      "function main(ctx)\n"
      "  local ranges = { {1, -0.4, 0.2}, {2, -0.1, 0.3}, {3, 0.0, 0.4} }\n"
      "  for _, r in ipairs(ranges) do\n"
      "    local cfg = instrument_call_stack.new({\n"
      "      instrument = \"QARRAY\",\n"
      "      command = \"CONFIGURE_SCAN\",\n"
      "      channel_group = \"source\",\n"
      "      channel = r[1],\n"
      "    })\n"
      "    ctx:call(cfg, r[2], r[3], 25, 0)\n"
      "  end\n"
      "  local s0 = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"DIFFERENTIAL_SCAN\",\n"
      "    channel_group = \"source\",\n"
      "    channel = 6,\n"
      "  })\n"
      "  local s1 = instrument_call_stack.new({\n"
      "    instrument = \"QARRAY\",\n"
      "    command = \"DIFFERENTIAL_SCAN\",\n"
      "    channel_group = \"source\",\n"
      "    channel = 7,\n"
      "  })\n"
      "  ctx:call(s0)\n"
      "  ctx:call(s1)\n"
      "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  assert_string_equal(output->status, "success");

  const buffer *traces[2] = {NULL, NULL};
  int scan_count = 0;
  for (int i = 0; i < output->step_count && scan_count < 2; i++) {
    if (strcmp(output->steps[i].verb, "DIFFERENTIAL_SCAN") == 0) {
      assert_int_equal(output->steps[i].return_count, 1);
      assert_int_equal(output->steps[i].returns[0].type, VAL_TYPE_BUFFER);
      assert_int_equal(output->steps[i].returns[0].value.buf_val.element_count,
                       25);
      traces[scan_count] =
          read_buffer(output->steps[i].returns[0].value.buf_val.buffer_id);
      assert_non_null(traces[scan_count]);
      scan_count++;
    }
  }
  assert_int_equal(scan_count, 2);
  assert_false(buffers_equal_f64(traces[0], traces[1], 1e-12));

  free_buffer(traces[0]);
  free_buffer(traces[1]);
  free_result(output);
  map_free(map);
}

static void test_multi_sensor_out_of_range_getter_fails(void **state) {
  (void)state;
  /* Channel 8 maps to sensor index 2, but device only has 2 sensors (indices 0,
   * 1) */
  const char *script = "function main(ctx)\n"
                       "  local cfg = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"CONFIGURE_SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 1,\n"
                       "  })\n"
                       "  ctx:call(cfg, -0.3, 0.3, 15, 0)\n"
                       "  local bad = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"DIFFERENTIAL_SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 8,\n"
                       "  })\n"
                       "  ctx:call(bad)\n"
                       "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  /* The plugin returns an error code for out-of-range getter channel 8,
   * so no DIFFERENTIAL_SCAN step should produce a data buffer. */
  int valid_scan_buffers = 0;
  for (int i = 0; i < output->step_count; i++) {
    if (strcmp(output->steps[i].verb, "DIFFERENTIAL_SCAN") == 0 &&
        output->steps[i].return_count > 0) {
      valid_scan_buffers++;
    }
  }
  assert_int_equal(valid_scan_buffers, 0);

  free_result(output);
  map_free(map);
}

static void test_multi_sensor_cache_hit_and_invalidation(void **state) {
  (void)state;
  const char *script = "function main(ctx)\n"
                       "  local cfg = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"CONFIGURE_SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 1,\n"
                       "  })\n"
                       "  ctx:call(cfg, -0.5, 0.5, 21, 0)\n"
                       "  local scan = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"SCAN\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 6,\n"
                       "  })\n"
                       "  ctx:call(scan)\n"
                       "  ctx:call(scan)\n"
                       "  local set_v = instrument_call_stack.new({\n"
                       "    instrument = \"QARRAY\",\n"
                       "    command = \"SET_VOLTAGE\",\n"
                       "    channel_group = \"source\",\n"
                       "    channel = 1,\n"
                       "  })\n"
                       "  ctx:call(set_v, 0.35)\n"
                       "  ctx:call(scan)\n"
                       "end\n";

  Map *map = map_new();
  const Result *output = perform_measurement(script, map);

  assert_non_null(output);
  assert_string_equal(output->status, "success");

  const buffer *scans[3] = {NULL, NULL, NULL};
  int scan_count = 0;
  for (int i = 0; i < output->step_count && scan_count < 3; i++) {
    if (strcmp(output->steps[i].verb, "SCAN") == 0) {
      scans[scan_count] =
          read_buffer(output->steps[i].returns[0].value.buf_val.buffer_id);
      assert_non_null(scans[scan_count]);
      assert_int_equal(scans[scan_count]->element_count, 21);
      scan_count++;
    }
  }
  assert_int_equal(scan_count, 3);
  /* First two back-to-back calls hit cache and must match exactly */
  assert_true(buffers_equal_f64(scans[0], scans[1], 0.0));
  /* SET_VOLTAGE invalidates cache, so third scan reflects new operating point
   */
  assert_false(buffers_equal_f64(scans[0], scans[2], 1e-12));

  free_buffer(scans[0]);
  free_buffer(scans[1]);
  free_buffer(scans[2]);
  free_result(output);
  map_free(map);
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;

  const struct CMUnitTest single_sensor_tests[] = {
      cmocka_unit_test_setup_teardown(test_startup, test_setup_server_fixture,
                                      test_teardown_server_fixture),
      cmocka_unit_test_setup_teardown(test_set_and_get_voltage,
                                      test_setup_server_fixture,
                                      test_teardown_server_fixture),
      cmocka_unit_test_setup_teardown(test_scan_1d, test_setup_server_fixture,
                                      test_teardown_server_fixture),
      cmocka_unit_test_setup_teardown(test_differential_scan_ray,
                                      test_setup_server_fixture,
                                      test_teardown_server_fixture),
      cmocka_unit_test_setup_teardown(test_scan_2d, test_setup_server_fixture,
                                      test_teardown_server_fixture),
      cmocka_unit_test_setup_teardown(test_get_and_set_bins,
                                      test_setup_server_fixture,
                                      test_teardown_server_fixture),
  };

  const struct CMUnitTest multi_sensor_tests[] = {
      cmocka_unit_test_setup_teardown(test_multi_sensor_separate_traces,
                                      test_setup_server_fixture,
                                      test_teardown_server_fixture),
      cmocka_unit_test_setup_teardown(test_multi_sensor_3gate_ray,
                                      test_setup_server_fixture,
                                      test_teardown_server_fixture),
      cmocka_unit_test_setup_teardown(
          test_multi_sensor_out_of_range_getter_fails,
          test_setup_server_fixture, test_teardown_server_fixture),
      cmocka_unit_test_setup_teardown(
          test_multi_sensor_cache_hit_and_invalidation,
          test_setup_server_fixture, test_teardown_server_fixture),
  };

  int rc = cmocka_run_group_tests(single_sensor_tests, global_group_setup,
                                  global_group_teardown);
  rc |= cmocka_run_group_tests(multi_sensor_tests, multi_sensor_group_setup,
                               global_group_teardown);
  return rc;
}
