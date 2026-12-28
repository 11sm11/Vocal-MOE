# bmoe-desktop: the native window around the web UI (docs/desktop-app.md). The system's own web
# view through the webview library (third_party/webview, header-only here): WebKit on macOS,
# WebView2 on Windows (its SDK headers fetched by the library's CMake), WebKitGTK on Linux. Built
# where those are found; a build without them still builds the server and the CLI.

if(NOT TARGET cpp-httplib)
    add_subdirectory(${CMAKE_SOURCE_DIR}/third_party/llama.cpp/vendor/cpp-httplib
                     ${CMAKE_BINARY_DIR}/vendor/cpp-httplib EXCLUDE_FROM_ALL)
endif()

# The rules apart from any window (app_core.h), for tests/desktop_test.cpp.
add_library(bmoe_desktop_core STATIC app_core.cpp mcp_config.cpp)
target_include_directories(bmoe_desktop_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(bmoe_desktop_core SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/third_party/llama.cpp/vendor)
target_compile_features(bmoe_desktop_core PUBLIC cxx_std_17)

if(NOT EXISTS "${CMAKE_SOURCE_DIR}/third_party/webview/CMakeLists.txt")
    message(STATUS "bmoe-desktop: third_party/webview is missing (git submodule update --init); not built")
    return()
endif()

set(BMOE_DESKTOP_OS_SOURCES "")
set(BMOE_DESKTOP_OS_LIBS "")
set(BMOE_DESKTOP_DEFS "")
if(APPLE)
    set(BMOE_DESKTOP_OS_SOURCES os_macos.mm)
    set(BMOE_DESKTOP_OS_LIBS "-framework AppKit" "-framework WebKit" "-framework UserNotifications"
        "-framework UniformTypeIdentifiers")
elseif(WIN32)
    # The app's icon, built into the executable (bmoe-desktop.rc.in).
    set(BMOE_DESKTOP_ICON "${CMAKE_SOURCE_DIR}/packaging/windows/bigmoeonedge.ico")
    configure_file(bmoe-desktop.rc.in ${CMAKE_CURRENT_BINARY_DIR}/bmoe-desktop.rc @ONLY)
    set(BMOE_DESKTOP_OS_SOURCES os_windows.cpp ${CMAKE_CURRENT_BINARY_DIR}/bmoe-desktop.rc)
    # sapi: Windows speech (SAPI 5) for spoken replies (sapi_tts.cpp).
    set(BMOE_DESKTOP_OS_LIBS comctl32 shell32 ole32 user32 sapi)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_search_module(BMOE_WEBKITGTK QUIET webkit2gtk-4.1 webkit2gtk-4.0)
        pkg_check_modules(BMOE_GTK3 QUIET gtk+-3.0)
        # The tray: only where the indicator library is there to build against. Without it closing
        # the window quits, as there is nowhere to keep the app.
        pkg_check_modules(BMOE_APPINDICATOR QUIET IMPORTED_TARGET ayatana-appindicator3-0.1)
    endif()
    if(NOT BMOE_WEBKITGTK_FOUND OR NOT BMOE_GTK3_FOUND)
        message(STATUS "bmoe-desktop: no WebKitGTK 4.1/4.0 with GTK 3 (libwebkit2gtk-4.1-dev); not built")
        return()
    endif()
    # The library takes the module it was found with rather than searching again.
    string(REGEX MATCH "^webkit2gtk-(4\\.[01])$" _api "${BMOE_WEBKITGTK_MODULE_NAME}")
    set(WEBVIEW_WEBKITGTK_API "${CMAKE_MATCH_1}")
    set(BMOE_DESKTOP_OS_SOURCES os_linux.cpp)
    if(BMOE_APPINDICATOR_FOUND)
        list(APPEND BMOE_DESKTOP_OS_LIBS PkgConfig::BMOE_APPINDICATOR)
        list(APPEND BMOE_DESKTOP_DEFS BMOE_HAVE_APPINDICATOR=1)
        message(STATUS "bmoe-desktop: tray through libayatana-appindicator3")
    else()
        message(STATUS "bmoe-desktop: no libayatana-appindicator3: no tray, closing the window quits")
    endif()
else()
    message(STATUS "bmoe-desktop: no web view for ${CMAKE_SYSTEM_NAME}; not built")
    return()
endif()

# The library header-only: none of its own builds, tests, docs or install rules.
set(WEBVIEW_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_STATIC_LIBRARY OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_INSTALL_TARGETS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_ENABLE_PACKAGING OFF CACHE BOOL "" FORCE)
set(WEBVIEW_ENABLE_CHECKS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_USE_COMPAT_MINGW OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_SOURCE_DIR}/third_party/webview ${CMAKE_BINARY_DIR}/third_party/webview EXCLUDE_FROM_ALL)
# Upstream's header, upstream's warnings: included as a system header.
set_property(TARGET webview_core_headers PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
             ${CMAKE_SOURCE_DIR}/third_party/webview/core/include)

# WIN32: a windowed program, with no console of its own.
# The Windows app's tools (tools_server.h): the Android app's tools, served over loopback HTTP.
# Custom tools run in QuickJS (third_party/quickjs, MIT).
set(BMOE_DESKTOP_TOOLS_SOURCES "")
if(WIN32)
    # The top-level project enables only CXX; QuickJS is C.
    enable_language(C)
    set(BMOE_QJS ${CMAKE_SOURCE_DIR}/third_party/quickjs)
    set(BMOE_QJS_CLANG "")
    if(MSVC)
        # QuickJS is written for GCC/Clang (__int128, __attribute__, __builtin_*). C is already
        # enabled by llama.cpp with cl, so its C files are compiled here with clang-cl (same MSVC
        # ABI) and archived; bmoe_quickjs is then that static library.
        find_program(BMOE_CLANG_CL clang-cl
            HINTS "${CMAKE_CXX_COMPILER}/../../../../Llvm/x64/bin"
                  "C:/Program Files/LLVM/bin"
                  "C:/Program Files/Microsoft Visual Studio/2022/Enterprise/VC/Tools/Llvm/x64/bin"
                  "C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/Llvm/x64/bin")
        if(NOT BMOE_CLANG_CL)
            message(FATAL_ERROR "clang-cl is needed to build QuickJS for the Windows app's tools")
        endif()
        set(BMOE_QJS_OBJS "")
        # int128_builtins.c supplies __udivti3 etc., which clang-cl emits for QuickJS's
        # unsigned __int128 division and the MSVC linker does not provide.
        foreach(src quickjs dtoa libregexp libunicode cutils win32-compat/int128_builtins)
            get_filename_component(name ${src} NAME)
            set(obj ${CMAKE_CURRENT_BINARY_DIR}/quickjs-clang/${name}.obj)
            add_custom_command(OUTPUT ${obj}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/quickjs-clang
                COMMAND "${BMOE_CLANG_CL}" /nologo /c /O2 /MD /w -DCONFIG_VERSION=\"2025-09-13\" -D_CRT_SECURE_NO_WARNINGS
                        -DWIN32_LEAN_AND_MEAN -DNOMINMAX /I${BMOE_QJS} /I${BMOE_QJS}/win32-compat /FI${BMOE_QJS}/win32-compat/win32-compat.h
                        "${BMOE_QJS}/${src}.c" /Fo${obj}
                DEPENDS ${BMOE_QJS}/${src}.c ${BMOE_QJS}/win32-compat/sys/time.h ${BMOE_QJS}/win32-compat/win32-compat.h
                        ${BMOE_QJS}/win32-compat/int128_builtins.c
                COMMENT "clang-cl ${src}.c"
                VERBATIM)
            list(APPEND BMOE_QJS_OBJS ${obj})
        endforeach()
        set(BMOE_QJS_LIB ${CMAKE_CURRENT_BINARY_DIR}/quickjs-clang/bmoe_quickjs.lib)
        add_custom_command(OUTPUT ${BMOE_QJS_LIB}
            COMMAND "${CMAKE_AR}" /nologo /OUT:${BMOE_QJS_LIB} ${BMOE_QJS_OBJS}
            DEPENDS ${BMOE_QJS_OBJS}
            VERBATIM)
        add_custom_target(bmoe_quickjs_clang DEPENDS ${BMOE_QJS_LIB})
        add_library(bmoe_quickjs STATIC IMPORTED GLOBAL)
        set_target_properties(bmoe_quickjs PROPERTIES IMPORTED_LOCATION ${BMOE_QJS_LIB})
        add_dependencies(bmoe_quickjs bmoe_quickjs_clang)
        set(BMOE_QJS_CLANG TRUE)
        message(STATUS "bmoe-desktop: QuickJS built with ${BMOE_CLANG_CL}")
    else()
        add_library(bmoe_quickjs STATIC ${BMOE_QJS}/quickjs.c ${BMOE_QJS}/dtoa.c ${BMOE_QJS}/libregexp.c
                                       ${BMOE_QJS}/libunicode.c ${BMOE_QJS}/cutils.c)
        target_include_directories(bmoe_quickjs PUBLIC ${BMOE_QJS})
        target_compile_definitions(bmoe_quickjs PRIVATE CONFIG_VERSION="2025-09-13")
        target_compile_options(bmoe_quickjs PRIVATE -w)
    endif()
    if(MSVC)
        # tools_server.cpp includes quickjs.h, whose 64-bit JSValue macros are C compound literals
        # with designated initializers; cl rejects them in C++ (/std:c++17), clang-cl accepts them.
        set(BMOE_TS_OBJ ${CMAKE_CURRENT_BINARY_DIR}/quickjs-clang/tools_server.obj)
        set(BMOE_WV2 "${CMAKE_BINARY_DIR}/_deps/microsoft_web_webview2-src/build/native/include")
        add_custom_command(OUTPUT ${BMOE_TS_OBJ}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/quickjs-clang
            COMMAND "${BMOE_CLANG_CL}" /nologo /c /TP /std:c++17 /EHsc /O2 /MD /W4 -utf-8
                    -DBMOE_VERSION=\"${PROJECT_VERSION}\"
                    /I${CMAKE_CURRENT_SOURCE_DIR} /I${CMAKE_SOURCE_DIR}/core/include /I${CMAKE_SOURCE_DIR}/server
                    /I${CMAKE_SOURCE_DIR}/frontend /I${CMAKE_SOURCE_DIR}/third_party/llama.cpp/vendor
                    /I${CMAKE_SOURCE_DIR}/third_party/webview/core/include /I${BMOE_WV2}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools_server.cpp /Fo${BMOE_TS_OBJ}
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools_server.cpp ${CMAKE_CURRENT_SOURCE_DIR}/tools_server.h
                    ${CMAKE_CURRENT_SOURCE_DIR}/mcp_config.h
                    ${CMAKE_CURRENT_SOURCE_DIR}/webview_fetch.h
                    ${CMAKE_CURRENT_SOURCE_DIR}/html_text.h
            COMMENT "clang-cl tools_server.cpp"
            VERBATIM)
        set_source_files_properties(${BMOE_TS_OBJ} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
        set(BMOE_DESKTOP_TOOLS_SOURCES ${BMOE_TS_OBJ})
    else()
        set(BMOE_DESKTOP_TOOLS_SOURCES tools_server.cpp)
    endif()
    list(APPEND BMOE_DESKTOP_OS_LIBS bmoe_quickjs ws2_32 advapi32)
endif()

if(BMOE_DESKTOP_TOOLS_SOURCES AND MSVC)
    # An imported library does not carry its build rule to what links it.
    set(BMOE_DESKTOP_QJS_DEP bmoe_quickjs_clang)
endif()
add_executable(bmoe-desktop WIN32 main.cpp supervisor.cpp sapi_tts.cpp ${BMOE_DESKTOP_OS_SOURCES} ${BMOE_DESKTOP_TOOLS_SOURCES})
if(WIN32)
    # Local image generation (image_gen.h), run through stable-diffusion.cpp's sd-cli.
    target_sources(bmoe-desktop PRIVATE image_gen.cpp webview_fetch.cpp)
    target_link_libraries(bmoe-desktop PRIVATE oleaut32)
endif()
bmoe_utf8_process(bmoe-desktop)
target_link_libraries(bmoe-desktop PRIVATE bmoe_desktop_core bmoe_server_platform cpp-httplib webview::core
                                           ${BMOE_DESKTOP_OS_LIBS})
target_include_directories(bmoe-desktop PRIVATE ${CMAKE_SOURCE_DIR}/core/include ${CMAKE_SOURCE_DIR}/server)
target_compile_definitions(bmoe-desktop PRIVATE BMOE_VERSION="${PROJECT_VERSION}" ${BMOE_DESKTOP_DEFS})
# Beside bmoe-server, which it starts from its own folder.
set_target_properties(bmoe-desktop PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
if(TARGET bmoe-server)
    add_dependencies(bmoe-desktop bmoe-server)
endif()
if(BMOE_DESKTOP_QJS_DEP)
    add_dependencies(bmoe-desktop ${BMOE_DESKTOP_QJS_DEP})
endif()
message(STATUS "bmoe-desktop: enabled")
