cmake_minimum_required(VERSION 3.20)
project(sc3k_port LANGUAGES NONE)

include(CTest)
find_program(GPRBUILD_EXECUTABLE gprbuild REQUIRED)

set(SC3K_ARCH "${CMAKE_HOST_SYSTEM_PROCESSOR}" CACHE STRING "GPR architecture")
set(port_project "${CMAKE_CURRENT_SOURCE_DIR}/sc3k_port.gpr")
set(test_project "${CMAKE_CURRENT_SOURCE_DIR}/tests/sc3k_tests.gpr")
set(ada_test_project "${CMAKE_CURRENT_SOURCE_DIR}/tests/sc3k_ada_tests.gpr")
set(test_build_root "${CMAKE_CURRENT_BINARY_DIR}/gpr")

foreach(mode IN ITEMS Verification Release)
    add_custom_target(${mode} ALL
        COMMAND "${GPRBUILD_EXECUTABLE}" -p -P "${port_project}"
            "-XSC3K_ARCH=${SC3K_ARCH}" "-XSC3K_BUILD_MODE=${mode}" -XSC3K_ABI_TEST=false
        VERBATIM)
    if(BUILD_TESTING)
        add_custom_target(${mode}_tests
            COMMAND "${GPRBUILD_EXECUTABLE}" -p -P "${test_project}"
                "-XSC3K_ARCH=${SC3K_ARCH}" "-XSC3K_BUILD_MODE=${mode}"
                -XSC3K_WRAP_HEAP=false
                "-XSC3K_TEST_BUILD_ROOT=${test_build_root}"
            VERBATIM)
        add_dependencies(${mode} ${mode}_tests)
        add_custom_target(${mode}_ada_tests
            COMMAND "${GPRBUILD_EXECUTABLE}" -p -P "${ada_test_project}"
                "-XSC3K_ARCH=${SC3K_ARCH}" "-XSC3K_BUILD_MODE=${mode}"
                "-XSC3K_TEST_BUILD_ROOT=${test_build_root}"
            VERBATIM)
        add_dependencies(${mode} ${mode}_ada_tests)
        if(mode STREQUAL "Verification")
            set(determinism_test_name test_determinism_sha256)
        else()
            set(determinism_test_name test_determinism_sha256_release)
        endif()
        add_test(NAME "${determinism_test_name}"
            COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/test_determinism_sha256")
        if(mode STREQUAL "Verification")
            add_test(NAME bench_megacity_1024
                COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/bench_megacity_1024"
                    --no-fail-timing --ticks 32)
        else()
            add_test(NAME bench_megacity_1024_release
                COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/bench_megacity_1024")
        endif()
        if(mode STREQUAL "Verification")
            set(test_name test_abi_layout)
        else()
            set(test_name test_abi_layout_release)
        endif()
        add_test(NAME "${test_name}"
            COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/test_abi_layout")
        if(mode STREQUAL "Verification")
            set(codec_test_name test_codecs_archive)
        else()
            set(codec_test_name test_codecs_archive_release)
        endif()
        add_test(NAME "${codec_test_name}"
            COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/test_codecs_archive")
        if(mode STREQUAL "Verification")
            set(gate_test_name test_m2_gate)
        else()
            set(gate_test_name test_m2_gate_release)
        endif()
        add_test(NAME "${gate_test_name}"
            COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/test_m2_gate")
        if(mode STREQUAL "Verification")
            set(m3_gate_test_name test_m3_gate)
        else()
            set(m3_gate_test_name test_m3_gate_release)
        endif()
        add_test(NAME "${m3_gate_test_name}"
            COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/test_m3_gate")
        if(mode STREQUAL "Verification")
            set(m4_gate_test_name test_m4_gate)
        else()
            set(m4_gate_test_name test_m4_gate_release)
        endif()
        add_test(NAME "${m4_gate_test_name}"
            COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/test_m4_gate")
        if(mode STREQUAL "Verification")
            set(m5_gate_test_name test_m5_gate)
        else()
            set(m5_gate_test_name test_m5_gate_release)
        endif()
        add_test(NAME "${m5_gate_test_name}"
            COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/test_m5_gate")
        if(mode STREQUAL "Verification")
            set(parity_test_name test_parity)
        else()
            set(parity_test_name test_parity_release)
        endif()
        add_test(NAME "${parity_test_name}"
            COMMAND "${test_build_root}/${SC3K_ARCH}/${mode}/test_parity")
    endif()
endforeach()

if(BUILD_TESTING)
    add_custom_target(Release_zero_alloc
        COMMAND "${GPRBUILD_EXECUTABLE}" -p -P "${test_project}"
            "-XSC3K_ARCH=${SC3K_ARCH}" -XSC3K_BUILD_MODE=Release -XSC3K_WRAP_HEAP=true
            "-XSC3K_TEST_BUILD_ROOT=${test_build_root}"
        VERBATIM)
    add_dependencies(Release Release_zero_alloc)
    add_test(NAME test_m2_zero_alloc
        COMMAND "${test_build_root}/${SC3K_ARCH}/Release/test_m2_zero_alloc")
    add_test(NAME test_m1_gate
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/bin/Release/sc3k-client"
            --headless --gate-m1 --load-city "Cities/Berlin, Germany.sc3")
    add_test(NAME test_m6_splitscreen_bench
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/bin/Release/sc3k-client" --bench-m6)
    set_tests_properties(
        bench_megacity_1024_release
        test_m2_gate_release
        test_m6_splitscreen_bench
        PROPERTIES RUN_SERIAL TRUE)
endif()
