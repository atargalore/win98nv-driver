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

# Ring-0 VxD host-testable core (zero FP, stack frames strictly <= 512 bytes).
add_library(nv9x_vxd_core STATIC
    src/vxd/pci_bar_pat.c
    src/vxd/vram_vmm.c
    src/vxd/gsp_radix3.c
    src/vxd/gsp_boot_rpc.c
    src/vxd/nvdisplay.c
    src/vxd/dos_3d_blit.c
    src/vxd/minivdd_vga.c
    src/vxd/vxd_main.c
)
target_include_directories(nv9x_vxd_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/vxd
)
target_link_libraries(nv9x_vxd_core PUBLIC nv9x_common)
target_compile_options(nv9x_vxd_core PRIVATE
    -Wframe-larger-than=512
    -Werror=frame-larger-than=512
)

# Later milestones add host tools under tools/ and Win32 PE targets under CMAKE_CROSSCOMPILING.

if(NV9X_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
    enable_testing()

    add_library(nv9x_mock_hw STATIC
        tests/mock/nv9x_mock_hw.c
    )
    target_include_directories(nv9x_mock_hw PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/mock
    )
    target_link_libraries(nv9x_mock_hw PUBLIC nv9x_vxd_core)

    add_executable(test_m1_abi_and_pci
        tests/test_m1_abi_and_pci.c
    )
    target_link_libraries(test_m1_abi_and_pci PRIVATE nv9x_common)
    add_test(NAME test_m1_abi_and_pci COMMAND test_m1_abi_and_pci)

    add_executable(test_m1_pci_pat_bootstage
        tests/test_m1_pci_pat_bootstage.c
    )
    target_link_libraries(test_m1_pci_pat_bootstage PRIVATE nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m1_pci_pat_bootstage COMMAND test_m1_pci_pat_bootstage)

    add_executable(test_m1_vram_vmm
        tests/test_m1_vram_vmm.c
    )
    target_link_libraries(test_m1_vram_vmm PRIVATE nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m1_vram_vmm COMMAND test_m1_vram_vmm)

    add_executable(test_m1_gsp_rpc
        tests/test_m1_gsp_rpc.c
    )
    target_link_libraries(test_m1_gsp_rpc PRIVATE nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m1_gsp_rpc COMMAND test_m1_gsp_rpc)

    add_executable(test_m1_nvdisplay_and_drv16
        tests/test_m1_nvdisplay_and_drv16.c
        src/drv16/nv9x_drv.c
    )
    target_include_directories(test_m1_nvdisplay_and_drv16 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/drv16
    )
    target_compile_definitions(test_m1_nvdisplay_and_drv16 PRIVATE
        NV9X_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_link_libraries(test_m1_nvdisplay_and_drv16 PRIVATE nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m1_nvdisplay_and_drv16 COMMAND test_m1_nvdisplay_and_drv16)

    add_executable(test_m2_minivdd_vga
        tests/test_m2_minivdd_vga.c
    )
    target_link_libraries(test_m2_minivdd_vga PRIVATE nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m2_minivdd_vga COMMAND test_m2_minivdd_vga)
endif()
