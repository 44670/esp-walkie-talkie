cmake_minimum_required(VERSION 3.16)

project(walkie_host_tests LANGUAGES CXX)

enable_testing()

add_executable(
    adpcm_roundtrip_test
    adpcm_roundtrip_test.cpp
    ../components/walkie_common/adpcm_ima.cpp
)

target_include_directories(
    adpcm_roundtrip_test
    PRIVATE
        ../components/walkie_common/include
)

target_compile_features(adpcm_roundtrip_test PRIVATE cxx_std_17)
target_compile_options(adpcm_roundtrip_test PRIVATE -Wall -Wextra)

add_test(NAME adpcm_roundtrip COMMAND adpcm_roundtrip_test)

add_executable(radio_controls_test radio_controls_test.cpp)
target_include_directories(radio_controls_test PRIVATE ../main ../components/walkie_common/include)
target_compile_features(radio_controls_test PRIVATE cxx_std_17)
target_compile_options(radio_controls_test PRIVATE -Wall -Wextra -UNDEBUG)
add_test(NAME radio_controls COMMAND radio_controls_test)
