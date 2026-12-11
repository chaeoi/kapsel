cmake_minimum_required(VERSION 3.20)
project(Kapsel LANGUAGES C CXX RC)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Configure with a Windows x64 toolchain.")
endif()

set(KAPSEL_VERSION "0.0.0-dev" CACHE STRING "Version displayed by the application")
if(KAPSEL_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
    set(KAPSEL_FILE_VERSION "${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3},0")
else()
    set(KAPSEL_FILE_VERSION "0,0,0,0")
endif()
configure_file(packaging/windows/version.h.in generated/version.h @ONLY)
configure_file(packaging/windows/kapsel.manifest generated/kapsel.manifest COPYONLY)

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(libyaml
    URL https://codeload.github.com/yaml/libyaml/tar.gz/refs/tags/0.2.5
    URL_HASH SHA256=fa240dbf262be053f3898006d502d514936c818e422afdcf33921c63bed9bf2e
    SOURCE_SUBDIR _populate_only)
FetchContent_MakeAvailable(libyaml)
set(BUILD_TESTING OFF CACHE BOOL "Build dependency tests")
set(BUILD_SHARED_LIBS OFF)
add_subdirectory("${libyaml_SOURCE_DIR}" "${libyaml_BINARY_DIR}" EXCLUDE_FROM_ALL)

add_executable(Kapsel WIN32
    src/launcher/main.cpp
    src/launcher/launcher_window.cpp
    src/windows/title_bar.c
    src/launcher/window_style.cpp
    src/launcher/settings.cpp
    src/diagnostics/session_log.cpp
    src/virtualization/boot_config.cpp
    src/virtualization/vm_session.cpp
    src/virtualization/qmp_client.cpp
    packaging/windows/kapsel.rc)
target_compile_features(Kapsel PRIVATE cxx_std_17)
target_compile_definitions(Kapsel PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00)
target_include_directories(Kapsel PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(Kapsel PRIVATE dwmapi comctl32 gdi32 shell32 advapi32 bcrypt yaml)
if(MINGW)
    target_compile_options(Kapsel PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic>)
    target_link_options(Kapsel PRIVATE -municode -static -static-libgcc -static-libstdc++)
endif()

install(TARGETS Kapsel RUNTIME DESTINATION .)
install(FILES packaging/kapsel.yml DESTINATION .)
install(FILES "${libyaml_SOURCE_DIR}/License" DESTINATION runtime/licenses RENAME libyaml-LICENSE)
install(FILES third_party/tabby/LICENSE DESTINATION runtime/licenses RENAME tabby-LICENSE)
