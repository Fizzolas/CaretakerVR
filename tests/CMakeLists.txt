# CaretakerVR -- unified headless test suite (all 7 Stage-1 suites, no headset).
#
# Built automatically from the top-level CMakeLists.txt when -DCVR_BUILD_TESTS=ON:
#   cmake -S . -B build-tests -G "Visual Studio 17 2022" -A x64 -DCVR_BUILD_TESTS=ON
#   cmake --build build-tests --config Release
#   ctest --test-dir build-tests -C Release --output-on-failure

set(CVR_SRC   "${CMAKE_SOURCE_DIR}/src")
set(CVR_TESTS "${CMAKE_CURRENT_SOURCE_DIR}")

function(cvr_add_test_exe name)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEFS" ${ARGN})
    add_executable(${name} ${ARG_SOURCES})
    target_include_directories(${name} PRIVATE "${CVR_SRC}" "${CVR_TESTS}")
    if(ARG_DEFS)
        target_compile_definitions(${name} PRIVATE ${ARG_DEFS})
    endif()
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 /permissive- /utf-8 /EHsc /wd4100)
        target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

# P2: math + rig
set(CVR_P2_SOURCES
    "${CVR_SRC}/math/mathx.cpp"
    "${CVR_SRC}/rig/attachment.cpp"
    "${CVR_SRC}/rig/calibration.cpp"
    "${CVR_SRC}/rig/aim.cpp"
    "${CVR_SRC}/rig/ik.cpp"
    "${CVR_SRC}/rig/body_slots.cpp"
    "${CVR_SRC}/rig/input_router.cpp"
    "${CVR_SRC}/rig/virtual_hmd.cpp"
    "${CVR_SRC}/rig/lumen_vr.cpp")

cvr_add_test_exe(test_math
    SOURCES "${CVR_TESTS}/test_math.cpp" ${CVR_P2_SOURCES})

cvr_add_test_exe(test_rig
    SOURCES "${CVR_TESTS}/test_rig.cpp" ${CVR_P2_SOURCES})

# P4: discovery + pattern ranking
cvr_add_test_exe(test_discovery
    SOURCES
        "${CVR_TESTS}/test_discovery.cpp"
        "${CVR_SRC}/introspect/patterns.cpp"
        "${CVR_SRC}/introspect/discovery.cpp")

# P3: interaction model + walkthrough + soak
cvr_add_test_exe(test_interaction
    SOURCES
        "${CVR_TESTS}/test_interaction.cpp"
        "${CVR_SRC}/interaction/model.cpp")

cvr_add_test_exe(sim_walkthrough
    SOURCES
        "${CVR_TESTS}/sim_walkthrough.cpp"
        "${CVR_SRC}/interaction/model.cpp")

cvr_add_test_exe(sim_soak
    SOURCES
        "${CVR_TESTS}/sim_soak.cpp"
        "${CVR_SRC}/interaction/model.cpp")

# S8 / S9: architectural contracts + Doctor diagnostics
cvr_add_test_exe(test_contracts
    SOURCES
        "${CVR_TESTS}/test_contracts.cpp"
        "${CVR_SRC}/diag/doctor.cpp"
    DEFS
        CVR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
