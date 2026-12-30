## The ai_tools target that lib_voice links for the VNR inference: the prebuilt
## library of the xmos-ai-tools Python package. lib_voice also runs xcore-opt
## of that package to convert the VNR model.
set(AI_TOOLS_VERSION 1.4.5)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND ${Python3_EXECUTABLE} -c "import os, xmos_ai_tools, xmos_ai_tools.runtime as rt; print(xmos_ai_tools.__version__ + ';' + os.path.dirname(rt.__file__))"
    OUTPUT_VARIABLE AI_TOOLS_INFO
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE AI_TOOLS_RESULT
)
if(NOT AI_TOOLS_RESULT EQUAL 0)
    message(FATAL_ERROR "Python package xmos-ai-tools not found. Run: pip install xmos-ai-tools==${AI_TOOLS_VERSION}")
endif()
list(GET AI_TOOLS_INFO 0 AI_TOOLS_FOUND_VERSION)
list(GET AI_TOOLS_INFO 1 AI_TOOLS_RUNTIME_PATH)
if(NOT AI_TOOLS_FOUND_VERSION STREQUAL AI_TOOLS_VERSION)
    message(FATAL_ERROR "xmos-ai-tools is ${AI_TOOLS_FOUND_VERSION}, but lib_voice needs ${AI_TOOLS_VERSION}")
endif()

add_library(ai_tools STATIC IMPORTED GLOBAL)
target_compile_definitions(ai_tools
    INTERFACE
        TF_LITE_STATIC_MEMORY
        TF_LITE_STRIP_ERROR_STRINGS
        XCORE
        NO_INTERPRETER
)
set_target_properties(ai_tools PROPERTIES
    LINKER_LANGUAGE CXX
    IMPORTED_LOCATION ${AI_TOOLS_RUNTIME_PATH}/lib/libxtflitemicro_xs3a.a
    INTERFACE_INCLUDE_DIRECTORIES ${AI_TOOLS_RUNTIME_PATH}/include
)
