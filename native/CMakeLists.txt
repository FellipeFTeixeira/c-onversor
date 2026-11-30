cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "" FORCE)
project(c-onversor VERSION 0.2.0 LANGUAGES C CXX)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
enable_testing()

find_package(ZLIB REQUIRED)
find_package(WebP CONFIG REQUIRED)
find_package(yyjson CONFIG REQUIRED)
find_package(yaml CONFIG REQUIRED)
find_library(XLSXWRITER_LIB NAMES xlsxwriter REQUIRED)
find_library(MINIZIP_LIB NAMES libminizips minizip REQUIRED)
find_library(BZ2_LIB NAMES bz2 REQUIRED)
find_package(xlsxio CONFIG REQUIRED)
find_package(qpdf CONFIG REQUIRED)

include(FetchContent)
set(WEBVIEW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_AMALGAMATION OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_STATIC_LIBRARY ON CACHE BOOL "" FORCE)
set(WEBVIEW_INSTALL_TARGETS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_ENABLE_CHECKS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_MSWEBVIEW2_VERSION "1.0.4370.26" CACHE STRING "" FORCE)
FetchContent_Declare(webview
  URL https://github.com/webview/webview/archive/refs/tags/0.12.0.tar.gz
  URL_HASH SHA256=e2c8d0bed3fcd13e624074448b7d3b1d0b0d03546a15839f17ee0013f2cba1db
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(webview)

if(MSVC)
  add_compile_options(/W4 /utf-8 /permissive- /MP1)
  add_compile_definitions(COBJMACROS UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

file(GLOB ENGINE_SRC CONFIGURE_DEPENDS src/engine/*.c)
add_library(conversor_engine STATIC ${ENGINE_SRC})
target_include_directories(conversor_engine PUBLIC src/engine)
# qpdf's exported config names its deps (jpeg.lib, libzs.lib) without a path.
target_link_directories(conversor_engine PUBLIC ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib)
target_link_libraries(conversor_engine PUBLIC ZLIB::ZLIB WebP::webp WebP::webpdemux yyjson::yyjson yaml
  ${XLSXWRITER_LIB} ${MINIZIP_LIB} ${BZ2_LIB} xlsxio::xlsxio_read_STATIC
  qpdf::libqpdf
  ole32 windowscodecs shlwapi oleaut32 uuid advapi32 shell32 version)

# Windows Runtime bridge (C++/WinRT): PDF rendering (Windows.Data.Pdf) and OCR (Windows.Media.Ocr).
# The only C++ in the project besides webview; plain-C API in src/winrt/cv_winrt.h.
file(GLOB WINRT_SRC CONFIGURE_DEPENDS src/winrt/*.cpp)
add_library(conversor_winrt STATIC ${WINRT_SRC})
target_include_directories(conversor_winrt PUBLIC src/winrt)
target_compile_features(conversor_winrt PRIVATE cxx_std_20)
target_compile_options(conversor_winrt PRIVATE /EHsc /bigobj /external:anglebrackets /external:W0)
target_link_libraries(conversor_winrt PUBLIC conversor_engine windowsapp)

set(APP_RES res/c-onversor.rc)
set(APP_COMMON src/app/settings.c src/app/jobs.c src/app/ipc.c src/app/events.c src/app/watch.c src/app/shell_menu.c)

add_executable(c-onversor-cli src/app/cli_main.c ${APP_RES})
target_link_libraries(c-onversor-cli PRIVATE conversor_engine conversor_winrt)
target_link_options(c-onversor-cli PRIVATE /MANIFEST:NO)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/app/wv2_host.c)
add_executable(c-onversor WIN32 src/app/main.c src/app/wv2_host.c src/app/pickers.c src/app/single_instance.c src/app/window_chrome.c
  ${APP_COMMON} ${APP_RES})
target_include_directories(c-onversor PRIVATE src/app ${microsoft_web_webview2_SOURCE_DIR}/build/native/include)
target_link_libraries(c-onversor PRIVATE conversor_engine conversor_winrt webview::core_static comctl32 version dwmapi)
target_link_options(c-onversor PRIVATE /SUBSYSTEM:WINDOWS /MANIFEST:NO)

endif()

add_executable(engine_tests tests/engine_tests.c)
target_link_libraries(engine_tests PRIVATE conversor_engine conversor_winrt)
add_test(NAME engine_tests COMMAND engine_tests)

# Windows Runtime bridge tests (render + OCR), owned by the native-app worker.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/winrt_tests.c)
  add_executable(winrt_tests tests/winrt_tests.c)
  target_link_libraries(winrt_tests PRIVATE conversor_engine conversor_winrt)
  add_test(NAME winrt_tests COMMAND winrt_tests WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/..)
endif()
