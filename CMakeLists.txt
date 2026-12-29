# For more information about build system see
# https://docs.espressif.com/projects/esp-idf/en/latest/api-guides/build-system.html
# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly

cmake_minimum_required(VERSION 3.10...3.25)

project(ciot_c)
enable_testing()

add_subdirectory(examples/device)
add_subdirectory(examples/cli)
add_subdirectory(examples/ciota)
add_subdirectory(examples/mbus_server)
add_subdirectory(examples/mbus_client)
add_subdirectory(examples/sparkplugb)
add_subdirectory(examples/proxy)
add_subdirectory(examples/testbench/host)
add_subdirectory(tests)
