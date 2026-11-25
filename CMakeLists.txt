cmake_minimum_required(VERSION 3.28)
project(obs-dynamic-delay VERSION 0.2.6 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
include(CTest)

if(BUILD_TESTING)
  add_executable(delay-tests tests/delay_tests.cpp)
  target_include_directories(delay-tests PRIVATE src)
  add_test(NAME delay-unit COMMAND delay-tests)
endif()

option(BUILD_PLUGIN "Build the OBS plugin" ON)
if(NOT BUILD_PLUGIN)
  return()
endif()
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "The OBS module requires MSVC on Windows x64.")
endif()

include(cmake/windows-preset.cmake)
set(OBS_SOURCE "" CACHE PATH "OBS Studio source checkout at the pinned commit")
set(OBS_BIN "" CACHE PATH "OBS Studio bin/64bit directory")
set(OBS_DEPS "" CACHE PATH "Unpacked Windows OBS dependencies")
set(OBS_QT "" CACHE PATH "Unpacked Windows OBS Qt dependencies")
foreach(required OBS_SOURCE OBS_BIN OBS_DEPS OBS_QT)
  if(NOT IS_DIRECTORY "${${required}}")
    message(FATAL_ERROR "Set ${required} or run scripts/build.ps1.")
  endif()
endforeach()
find_package(Git REQUIRED)
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${OBS_SOURCE}" rev-parse HEAD
  OUTPUT_VARIABLE source_commit OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
if(NOT source_commit STREQUAL OBS_COMMIT)
  message(FATAL_ERROR "OBS source must be ${OBS_VERSION} (${OBS_COMMIT}).")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(OBS_RELEASE_CANDIDATE 0)
set(OBS_BETA 0)
configure_file("${OBS_SOURCE}/libobs/obsconfig.h.in" "${CMAKE_CURRENT_BINARY_DIR}/obsconfig.h" @ONLY)
set(Qt6_DIR "${OBS_QT}/lib/cmake/Qt6")
find_package(Qt6 6.11.1 EXACT REQUIRED COMPONENTS Widgets)
set(obs_imports "")
foreach(binary obs obs-frontend-api w32-pthreads)
  set(def "${CMAKE_CURRENT_BINARY_DIR}/${binary}.def")
  set(import "${CMAKE_CURRENT_BINARY_DIR}/${binary}.lib")
  add_custom_command(OUTPUT "${import}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ImportExports.py" "${OBS_BIN}/${binary}.dll" "${def}"
    COMMAND "${CMAKE_AR}" /nologo /machine:x64 "/def:${def}" "/out:${import}"
    DEPENDS "${OBS_BIN}/${binary}.dll" cmake/ImportExports.py
    VERBATIM)
  list(APPEND obs_imports "${import}")
endforeach()
add_custom_target(obs-imports DEPENDS ${obs_imports})
set(transport vendor/obs/obs-outputs)
set(shared vendor/obs/shared)
enable_language(RC)
configure_file(cmake/module.rc.in module.rc)
add_library(obs-dynamic-delay MODULE
  src/plugin.cpp src/output.cpp src/holding.cpp "${CMAKE_CURRENT_BINARY_DIR}/module.rc"
  ${transport}/rtmp-stream.c ${transport}/rtmp-windows.c
  ${transport}/rtmp-av1.c ${transport}/flv-mux.c ${transport}/net-if.c
  ${transport}/librtmp/amf.c ${transport}/librtmp/cencode.c ${transport}/librtmp/hashswf.c
  ${transport}/librtmp/log.c ${transport}/librtmp/md5.c ${transport}/librtmp/parseurl.c
  ${transport}/librtmp/rtmp.c
  ${shared}/happy-eyeballs/happy-eyeballs.c ${shared}/opts-parser/opts-parser.c)
add_dependencies(obs-dynamic-delay obs-imports)
target_include_directories(obs-dynamic-delay PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}"
  "${OBS_SOURCE}/libobs" "${OBS_SOURCE}/frontend/api" "${OBS_SOURCE}/deps/w32-pthreads"
  "${OBS_DEPS}/include" ${shared}/happy-eyeballs ${shared}/opts-parser)
target_compile_definitions(obs-dynamic-delay PRIVATE USE_MBEDTLS CRYPTO
  _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_compile_options(obs-dynamic-delay PRIVATE /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/W4>)
target_link_directories(obs-dynamic-delay PRIVATE "${OBS_DEPS}/lib")
target_link_libraries(obs-dynamic-delay PRIVATE ${obs_imports} Qt6::Widgets
  mbedtls mbedx509 mbedcrypto zlib jansson avcodec avformat avutil swscale
  crypt32 iphlpapi winmm ws2_32 bcrypt)
set_target_properties(obs-dynamic-delay PROPERTIES PREFIX "")
install(TARGETS obs-dynamic-delay RUNTIME DESTINATION obs-dynamic-delay LIBRARY DESTINATION obs-dynamic-delay)
install(FILES LICENSE DESTINATION obs-dynamic-delay)
install(DIRECTORY data DESTINATION obs-dynamic-delay)
install(DIRECTORY vendor/licenses DESTINATION obs-dynamic-delay)
