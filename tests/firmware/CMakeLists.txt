cmake_minimum_required(VERSION 3.20)
project(wlwtxjs_ble_dht11_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
enable_testing()

add_executable(proto_test
    proto_test.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/src/proto/proto.c
)
target_include_directories(proto_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/src/proto
)
target_compile_options(proto_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME proto_test COMMAND proto_test)
