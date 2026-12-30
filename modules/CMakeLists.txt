

## Add frameworks
## fwk_core pins lib_xcore_math 2.x, and lib_voice needs 3.x. So this adds the
## fwk_core modules one by one, with the lib_xcore_math of this repository.
add_subdirectory(xcore_math/lib_xcore_math)
foreach(CORE_MODULE clock_control l2_cache legacy_compat multitile_support otpinfo random trycatch utils)
    add_subdirectory(core/modules/${CORE_MODULE})
endforeach()
if(${CMAKE_SYSTEM_NAME} STREQUAL XCORE_XS3A)
    add_library(framework_core_general INTERFACE)
    target_link_libraries(framework_core_general
        INTERFACE
            framework_core_clock_control
            framework_core_legacy_compat
            framework_core_utils
            lib_l2_cache
            lib_otpinfo
            lib_random
            lib_trycatch
            lib_xcore_math
    )
    add_library(core::general ALIAS framework_core_general)
endif()


add_subdirectory(io)
add_subdirectory(lib_qspi_fast_read)
add_subdirectory(rtos)

if(${CMAKE_SYSTEM_NAME} STREQUAL XCORE_XS3A)
    ## Need to guard so host targets will not be built
    include(ai_tools.cmake)
    add_subdirectory(voice/lib_voice)
endif()

## Add additional modules
add_subdirectory(asr)
add_subdirectory(audio_pipelines)
add_subdirectory(sample_rate_conversion)
add_subdirectory(xscope_fileio)
