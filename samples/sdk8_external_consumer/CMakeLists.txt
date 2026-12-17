cmake_minimum_required(VERSION 3.28)

if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()

set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded)

project(OpenOmegaExternalConsumerSample VERSION 0.1.0 LANGUAGES CXX)

# Match OpenOmegaSDK's MSVC runtime library contract (/MT in Release,
# /MDd in Debug, /MD in RelWithDebInfo) so static SDK archives link cleanly
# across all configurations on MSVC while remaining a no-op on GCC/Clang.
set(CMAKE_MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>$<$<NOT:$<CONFIG:Release>>:DLL>"
)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(OpenOmegaSDK 0.1.0 CONFIG REQUIRED)

add_executable(openomega_sdk8_external_consumer
    main.cpp
)

target_link_libraries(openomega_sdk8_external_consumer PRIVATE
    OpenOmega::omega_assets
    OpenOmega::omega_simulation
    OpenOmega::omega_gameplay
    OpenOmega::omega_persistence
    OpenOmega::omega_profiles
)

if(MSVC)
    target_compile_options(openomega_sdk8_external_consumer PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(openomega_sdk8_external_consumer PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
        -Wno-missing-field-initializers
    )
endif()
