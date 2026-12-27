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

# Assemble relocatable VBE 4F0Ah PM table from single-source vbe_pm16.asm.
find_program(NASM_EXECUTABLE nasm REQUIRED)
set(VBE_PM16_OBJ "${CMAKE_CURRENT_BINARY_DIR}/vbe_pm16_host.o")
add_custom_command(
    OUTPUT "${VBE_PM16_OBJ}"
    COMMAND "${NASM_EXECUTABLE}" -f elf64 -DNV9X_ELF64
            -o "${VBE_PM16_OBJ}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/vxd/vbe_pm16.asm"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/vxd/vbe_pm16.asm"
    COMMENT "Assembling src/vxd/vbe_pm16.asm (ELF64)"
    VERBATIM
)
set_source_files_properties("${VBE_PM16_OBJ}" PROPERTIES
    EXTERNAL_OBJECT TRUE
    GENERATED TRUE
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
    src/vxd/vbe30.c
    src/vxd/vxd_main.c
    "${VBE_PM16_OBJ}"
)
target_include_directories(nv9x_vxd_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/vxd
)
target_link_libraries(nv9x_vxd_core PUBLIC nv9x_common)
target_compile_options(nv9x_vxd_core PRIVATE
    -Wframe-larger-than=512
    -Werror=frame-larger-than=512
)

# Host tools under tools/
add_executable(makeshared
    tools/makeshared.c
)
set_target_properties(makeshared PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools"
)

# DirectDraw 1-7 HAL library (host-testable, zero WineD3D dependencies).
add_library(nv9x_dd32_hal STATIC
    src/dd32/ddraw_hal.c
    src/dd32/d3d_vb_ring.c
    src/dd32/d3d_hal_dp2.c
    src/dd32/sm8x_frontend.c
    src/dd32/sm8x_encode.c
)
target_include_directories(nv9x_dd32_hal PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/dd32
)
target_link_libraries(nv9x_dd32_hal PUBLIC nv9x_common)

# Dual-TMU Voodoo2 Glide 2.x/3.0 shared core encoder (host-testable).
add_library(nv9x_glide_core STATIC
    src/glide/glide_core.c
)
target_include_directories(nv9x_glide_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/glide
)
target_link_libraries(nv9x_glide_core PUBLIC nv9x_dd32_hal nv9x_common)

# PowerVR Series 1 (PCX1/PCX2) SGL core (host-testable).
add_library(nv9x_pvr_core STATIC
    src/pvr/sgl_ini.c
    src/pvr/sgl_frontend.c
    src/pvr/sgl_nv9x_backend.c
)
target_include_directories(nv9x_pvr_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/pvr
)
target_link_libraries(nv9x_pvr_core PUBLIC nv9x_dd32_hal nv9x_common)

# OpenGL 1.5 / 2.1 WGL ICD & Mesa 24.3.x nvc0 winsys bridge (host-testable).
add_library(nv9x_gl_core STATIC
    src/gl/nvgl9x_winsys.c
    src/gl/nvgl9x_icd.c
)
target_include_directories(nv9x_gl_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/gl
)
target_link_libraries(nv9x_gl_core PUBLIC nv9x_common)

# Later milestones add Win32 PE targets under CMAKE_CROSSCOMPILING.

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

    add_executable(test_m2_vbe30
        tests/test_m2_vbe30.c
    )
    target_link_libraries(test_m2_vbe30 PRIVATE nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m2_vbe30 COMMAND test_m2_vbe30)

    add_executable(test_m2_vbeaf
        tests/test_m2_vbeaf.c
        src/dos/vbeaf_drv.c
    )
    target_include_directories(test_m2_vbeaf PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/dos
    )
    target_compile_definitions(test_m2_vbeaf PRIVATE
        NV9X_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        NV9X_VBEAF_HOST=1
    )
    target_link_libraries(test_m2_vbeaf PRIVATE nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m2_vbeaf COMMAND test_m2_vbeaf)

    add_executable(test_m3_makeshared_and_ddraw
        tests/test_m3_makeshared_and_ddraw.c
    )
    target_compile_definitions(test_m3_makeshared_and_ddraw PRIVATE
        NV9X_MAKESHARE_EXE="$<TARGET_FILE:makeshared>"
    )
    add_dependencies(test_m3_makeshared_and_ddraw makeshared)
    target_link_libraries(test_m3_makeshared_and_ddraw PRIVATE nv9x_dd32_hal nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m3_makeshared_and_ddraw COMMAND test_m3_makeshared_and_ddraw)

    add_executable(test_m3_vb_ring
        tests/test_m3_vb_ring.c
    )
    target_link_libraries(test_m3_vb_ring PRIVATE nv9x_dd32_hal nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m3_vb_ring COMMAND test_m3_vb_ring)

    add_executable(test_m3_sm8x_compiler
        tests/test_m3_sm8x_compiler.c
    )
    target_link_libraries(test_m3_sm8x_compiler PRIVATE nv9x_dd32_hal)
    add_test(NAME test_m3_sm8x_compiler COMMAND test_m3_sm8x_compiler)

    add_executable(test_m3_d3d_tnl_dp2
        tests/test_m3_d3d_tnl_dp2.c
    )
    target_compile_definitions(test_m3_d3d_tnl_dp2 PRIVATE
        NV9X_NVDD32_DLL="${CMAKE_CURRENT_SOURCE_DIR}/dist/nv9x/NVDD32.DLL"
    )
    target_link_libraries(test_m3_d3d_tnl_dp2 PRIVATE nv9x_dd32_hal nv9x_vxd_core nv9x_mock_hw)
    add_test(NAME test_m3_d3d_tnl_dp2 COMMAND test_m3_d3d_tnl_dp2)

    add_executable(test_m4_glide
        tests/test_m4_glide.c
    )
    target_compile_definitions(test_m4_glide PRIVATE
        NV9X_GLIDE2X_DLL="${CMAKE_CURRENT_SOURCE_DIR}/dist/nv9x/GLIDE2X.DLL"
        NV9X_GLIDE3X_DLL="${CMAKE_CURRENT_SOURCE_DIR}/dist/nv9x/GLIDE3X.DLL"
        NV9X_GLIDE2X_OVL="${CMAKE_CURRENT_SOURCE_DIR}/dist/nv9x/GLIDE2X.OVL"
    )
    target_link_libraries(test_m4_glide PRIVATE nv9x_glide_core nv9x_dd32_hal nv9x_common)
    add_test(NAME test_m4_glide COMMAND test_m4_glide)

    add_executable(test_m4_powervr_sgl
        tests/test_m4_powervr_sgl.c
    )
    target_compile_definitions(test_m4_powervr_sgl PRIVATE
        NV9X_SGL_DLL="${CMAKE_CURRENT_SOURCE_DIR}/dist/nv9x/SGL.DLL"
        NV9X_SGLHW_INI="${CMAKE_CURRENT_SOURCE_DIR}/dist/nv9x/SGLHW.INI"
    )
    target_link_libraries(test_m4_powervr_sgl PRIVATE nv9x_pvr_core nv9x_dd32_hal nv9x_common)
    add_test(NAME test_m4_powervr_sgl COMMAND test_m4_powervr_sgl)

    add_executable(test_m4_opengl_icd
        tests/test_m4_opengl_icd.c
    )
    target_include_directories(test_m4_opengl_icd PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/gl
    )
    target_compile_definitions(test_m4_opengl_icd PRIVATE
        NV9X_NVGL9X_DLL="${CMAKE_CURRENT_SOURCE_DIR}/dist/nv9x/NVGL9X.DLL"
    )
    target_link_libraries(test_m4_opengl_icd PRIVATE nv9x_gl_core nv9x_vxd_core nv9x_mock_hw nv9x_common)
    add_test(NAME test_m4_opengl_icd COMMAND test_m4_opengl_icd)

    add_library(nv9x_cpl_core STATIC
        src/cpl/nv9x_cpl_pages.c
        src/cpl/nv9x_cpl_main.c
    )
    target_include_directories(nv9x_cpl_core PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src/cpl
    )
    target_link_libraries(nv9x_cpl_core PUBLIC nv9x_common m)

    add_executable(test_m4_cpl
        tests/test_m4_cpl.c
    )
    target_link_libraries(test_m4_cpl PRIVATE nv9x_cpl_core nv9x_vxd_core nv9x_mock_hw nv9x_common m)
    add_test(NAME test_m4_cpl COMMAND test_m4_cpl)
endif()
