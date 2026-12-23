find_package(plplot CONFIG REQUIRED)

add_executable(qarray-visualize
  visualize_device.cpp
)

target_include_directories(qarray-visualize
  PRIVATE
    ${PROJECT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(qarray-visualize
  PRIVATE
    falcon-qarray-device
    pybind11::embed
    PLPLOT::plplot
)

target_compile_features(qarray-visualize
  PRIVATE
    cxx_std_17
)
