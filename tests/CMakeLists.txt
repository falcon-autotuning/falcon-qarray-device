find_package(GTest CONFIG REQUIRED)

add_executable(falcon-qarray-device_tests
  test_device.cpp
  test_scan_physics.cpp
  test_noise.cpp
)

target_include_directories(falcon-qarray-device_tests
  PRIVATE
    ${PROJECT_SOURCE_DIR}/include
    ${PROJECT_SOURCE_DIR}/examples
)

target_link_libraries(falcon-qarray-device_tests
  PRIVATE
    falcon-qarray-device
    GTest::gtest
    pybind11::embed
)

target_compile_features(falcon-qarray-device_tests
  PRIVATE
    cxx_std_17
)

include(GoogleTest)

gtest_discover_tests(
  falcon-qarray-device_tests

  PROPERTIES
    ENVIRONMENT
      "FALCON_QARRAY_PYTHON_PATH=${PROJECT_SOURCE_DIR}/src;FALCON_QARRAY_VENV_SITE_PACKAGES=${PYTHON_SITE_PACKAGES}"
)

# ============================================================
# Optional Instrument Script Server integration tests
# ============================================================

if(BUILD_INTEGRATION_TESTS)

  if(NOT BUILD_PLUGINS)
    message(FATAL_ERROR
      "BUILD_INTEGRATION_TESTS requires BUILD_PLUGINS=ON"
    )
  endif()

  find_package(isa-test-utils CONFIG REQUIRED)
  find_package(cmocka CONFIG REQUIRED)

  # ----------------------------------------------------------
  # Locate Instrument Script Server
  # ----------------------------------------------------------

  # The server is installed as a host tool using x64-linux,
  # while the application/plugin may use x64-linux-dynamic.

  set(_ISS_SEARCH_PATHS)

  # First search the host triplet.
  if(DEFINED VCPKG_HOST_TRIPLET AND
    NOT "${VCPKG_HOST_TRIPLET}" STREQUAL "")

    list(APPEND _ISS_SEARCH_PATHS
      "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/bin"
      "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/instrument-script-server"
    )

  endif()

  # Then search the target triplet.
  if(DEFINED VCPKG_TARGET_TRIPLET AND
    NOT "${VCPKG_TARGET_TRIPLET}" STREQUAL "")

    list(APPEND _ISS_SEARCH_PATHS
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/instrument-script-server"
    )

  endif()

  # Project-local fallback for the known host installation.
  list(APPEND _ISS_SEARCH_PATHS
    "${PROJECT_SOURCE_DIR}/vcpkg_installed/x64-linux/bin"
    "${PROJECT_SOURCE_DIR}/vcpkg_installed/x64-linux/tools/instrument-script-server"
  )

  list(REMOVE_DUPLICATES _ISS_SEARCH_PATHS)

  find_program(INSTRUMENT_SCRIPT_SERVER_EXECUTABLE
    NAMES instrument-script-server
    PATHS ${_ISS_SEARCH_PATHS}
    NO_DEFAULT_PATH
  )

  if(NOT INSTRUMENT_SCRIPT_SERVER_EXECUTABLE)
    message(FATAL_ERROR
      "instrument-script-server executable was not found.\n"
      "Searched: ${_ISS_SEARCH_PATHS}\n"
      "VCPKG_HOST_TRIPLET=${VCPKG_HOST_TRIPLET}\n"
      "VCPKG_TARGET_TRIPLET=${VCPKG_TARGET_TRIPLET}"
    )
  endif()

  message(STATUS
    "Found instrument-script-server: "
    "${INSTRUMENT_SCRIPT_SERVER_EXECUTABLE}"
  )

  get_filename_component(
    INSTRUMENT_SCRIPT_SERVER_BIN_DIR
    "${INSTRUMENT_SCRIPT_SERVER_EXECUTABLE}"
    DIRECTORY
  )

  # ----------------------------------------------------------
  # Embed ISA and configuration fixtures
  # ----------------------------------------------------------

  file(GLOB_RECURSE ISA_FILES
    "${PROJECT_SOURCE_DIR}/isa/*"
  )

  file(GLOB_RECURSE CONFIG_FILES
    "${PROJECT_SOURCE_DIR}/tests/config/*"
  )

  set(
    GENERATED_INCLUDE_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/include/falcon-qarray-device"
  )

  file(MAKE_DIRECTORY
    "${GENERATED_INCLUDE_DIR}"
  )

  set(
    EMBED_HEADER
    "${GENERATED_INCLUDE_DIR}/embedded_bundle.h"
  )

  isa_test_utils_embed_bundle(
    OUTPUT "${EMBED_HEADER}"
    ISA_FILES ${ISA_FILES}
    CONFIG_FILES ${CONFIG_FILES}
  )

  add_custom_target(
    embed_bundle
    DEPENDS "${EMBED_HEADER}"
  )

  # ----------------------------------------------------------
  # Integration test executable
  # ----------------------------------------------------------

  add_executable(qarray-instrument-test
    test_plugin.c
  )

  add_dependencies(
    qarray-instrument-test
    embed_bundle
    qarray_plugin
  )

  target_compile_definitions(qarray-instrument-test
    PRIVATE
      BUILD_PLUGIN_PATH="$<TARGET_FILE:qarray_plugin>"
      TEST_DEVICE_CONFIG_PATH="${PROJECT_SOURCE_DIR}/tests/config/test-qarray-device.yml"
      TEST_MULTI_SENSOR_CONFIG_PATH="${PROJECT_SOURCE_DIR}/tests/config/test-2s.yml"
  )

  target_include_directories(qarray-instrument-test
    PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}/include"
      "${PROJECT_SOURCE_DIR}/include"
  )

  target_link_libraries(qarray-instrument-test
    PRIVATE
      instrument-plugin-api::host
      instrument-plugin-api::plugin
      instrument-data::instrument-data
      isa-test-utils::isa-test-utils
      cmocka::cmocka
  )

  add_test(
    NAME qarray-instrument-test
    COMMAND qarray-instrument-test
  )

  # ----------------------------------------------------------
  # Runtime environment
  # ----------------------------------------------------------

  set(
    VCPKG_TARGET_LIB_DIR
    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib"
  )

  set(
    VCPKG_HOST_LIB_DIR
    "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/lib"
  )

  set_tests_properties(qarray-instrument-test
    PROPERTIES

      WORKING_DIRECTORY
        "${CMAKE_BINARY_DIR}"

      ENVIRONMENT
        "PATH=${INSTRUMENT_SCRIPT_SERVER_BIN_DIR}:$ENV{PATH};LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}:${VCPKG_TARGET_LIB_DIR}:${VCPKG_HOST_LIB_DIR}:$ENV{LD_LIBRARY_PATH};FALCON_QARRAY_PYTHON_PATH=${PROJECT_SOURCE_DIR}/src;FALCON_QARRAY_VENV_SITE_PACKAGES=${PYTHON_SITE_PACKAGES}"
  )

endif()
