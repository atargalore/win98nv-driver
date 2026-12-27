cmake_minimum_required(VERSION 3.20)
project(nv9x C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(NV9X_BUILD_TESTS "Build host-side unit tests" ON)

# Shared common warnings for host libraries and tests.
add_compile_options(-Wall -Wextra -Werror)

# Common Ring-0-safe library (no floating-point operations in nv9x_config.c).
add_library(nv9x_common STATIC
    src/common/nv9x_config.c
)
target_include_directories(nv9x_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Later milestones add Ring-0 VxD host-test objects (with -Wframe-larger-than=512),
# host tools under tools/, and Win32 PE targets under CMAKE_CROSSCOMPILING.

if(NV9X_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
    enable_testing()

    add_executable(test_m1_abi_and_pci
        tests/test_m1_abi_and_pci.c
    )
    target_link_libraries(test_m1_abi_and_pci PRIVATE nv9x_common)
    add_test(NAME test_m1_abi_and_pci COMMAND test_m1_abi_and_pci)
endif()
