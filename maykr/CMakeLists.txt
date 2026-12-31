cmake_minimum_required(VERSION 3.24)
if(NOT DEFINED VCPKG_TARGET_TRIPLET)
    set(VCPKG_TARGET_TRIPLET x64-windows-static CACHE STRING "vcpkg triplet")
endif()
project(MaykrCore VERSION 0.1.2 LANGUAGES C CXX)
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Maykr requires the x64 MSVC toolchain.")
endif()
if(VCPKG_TARGET_TRIPLET STREQUAL "x64-windows-static")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(MAYKR_PLAYTEST "Enable local playtest rooms and commands" OFF)
add_compile_definitions(MAYKR_PLAYTEST=$<BOOL:${MAYKR_PLAYTEST}> NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
add_compile_options(/utf-8 "$<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>" /bigobj)
set(MAYKR_CATALOG "${CMAKE_CURRENT_SOURCE_DIR}/../../DarkAges-AP-World/worlds/doom_the_dark_ages/catalog.json" CACHE FILEPATH "World catalog")
if(NOT EXISTS "${MAYKR_CATALOG}")
    message(FATAL_ERROR "Set MAYKR_CATALOG to the world's catalog.json.")
endif()
find_package(nlohmann_json CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
find_path(WEBSOCKETPP_INCLUDE_DIR websocketpp/client.hpp PATHS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/websocketpp NO_DEFAULT_PATH REQUIRED)
find_path(ASIO_INCLUDE_DIR asio.hpp REQUIRED)
find_path(VALIJSON_INCLUDE_DIR valijson/validator.hpp REQUIRED)

set(MAYKR_SOURCES src/config.cpp src/campaign.cpp src/catalog.cpp src/ap_session.cpp src/playtest.cpp)
if(CMAKE_GENERATOR MATCHES "Ninja")
    # localized MSVC include output can leave Ninja without header dependencies
    set_property(SOURCE ${MAYKR_SOURCES} src/client_link.cpp src/engine.cpp src/hooks.cpp tests/campaign.cpp tools/client.cpp
        APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/maykr.h")
    set_property(SOURCE src/engine.cpp src/hooks.cpp
        APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/engine.h")
    set_property(SOURCE src/hooks.cpp
        APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/saves.inl")
    set_property(SOURCE src/engine.cpp
        APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/pickups.inl" "${CMAKE_CURRENT_SOURCE_DIR}/src/combat.inl")
    set_property(SOURCE tools/stage_logo.cpp tools/atlan_banks.cpp
        APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/atlan_banks.h")
endif()
add_library(maykr STATIC ${MAYKR_SOURCES} src/client_link.cpp)
target_include_directories(maykr PUBLIC src PRIVATE third_party/apclientpp third_party/wswrap/include
    ${WEBSOCKETPP_INCLUDE_DIR} ${ASIO_INCLUDE_DIR} ${VALIJSON_INCLUDE_DIR})
target_compile_definitions(maykr PRIVATE AP_NO_DEFAULT_DATA_PACKAGE_STORE ASIO_STANDALONE _WEBSOCKETPP_CPP11_STL_ VALIJSON_USE_EXCEPTIONS=1)
target_link_libraries(maykr PUBLIC nlohmann_json::nlohmann_json PRIVATE
    OpenSSL::SSL OpenSSL::Crypto ZLIB::ZLIB ws2_32 crypt32 bcrypt)

set(mh third_party/minhook)
add_library(minhook STATIC ${mh}/src/buffer.c ${mh}/src/hook.c
    ${mh}/src/trampoline.c ${mh}/src/hde/hde64.c)
target_include_directories(minhook PUBLIC ${mh}/include)
add_library(winmm SHARED bootstrap/proxy.cpp src/engine.cpp src/hooks.cpp)
target_compile_definitions(winmm PRIVATE MAYKR_VERSION="${PROJECT_VERSION}")
target_link_libraries(winmm PRIVATE maykr minhook OpenSSL::Crypto)
add_executable(maykr-client tools/client.cpp)
target_link_libraries(maykr-client PRIVATE maykr)
add_executable(StageLogo tools/stage_logo.cpp tools/atlan_banks.cpp tools/logo_decls.rc)
target_link_libraries(StageLogo PRIVATE nlohmann_json::nlohmann_json)
set(logo_decls "${CMAKE_CURRENT_SOURCE_DIR}/../content/files/decls")
target_include_directories(StageLogo PRIVATE "${logo_decls}")
foreach(type modelasset material2)
    set_property(SOURCE tools/logo_decls.rc APPEND PROPERTY OBJECT_DEPENDS
        "${logo_decls}/${type}/art/pickups/archipelago/logo.decl")
endforeach()

enable_testing()
add_executable(maykr-tests EXCLUDE_FROM_ALL tests/campaign.cpp ${MAYKR_SOURCES})
target_include_directories(maykr-tests PRIVATE tests src third_party/apclientpp ${VALIJSON_INCLUDE_DIR})
target_compile_definitions(maykr-tests PRIVATE MAYKR_TEST_CLOCK AP_NO_DEFAULT_DATA_PACKAGE_STORE VALIJSON_USE_EXCEPTIONS=1)
target_link_libraries(maykr-tests PRIVATE nlohmann_json::nlohmann_json)
foreach(scenario checks delivery equipment isolation purchases recovery victory)
    add_test(NAME ${scenario} COMMAND maykr-tests ${scenario} "${MAYKR_CATALOG}")
endforeach()

set_target_properties(winmm maykr-client StageLogo PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
add_custom_target(maykr-catalog
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/$<CONFIG>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MAYKR_CATALOG}" "${CMAKE_BINARY_DIR}/$<CONFIG>/catalog.json"
    VERBATIM)
add_dependencies(winmm maykr-catalog)
add_dependencies(maykr-client maykr-catalog)
install(TARGETS winmm StageLogo RUNTIME DESTINATION .)
install(FILES "${MAYKR_CATALOG}" DESTINATION .)
install(FILES ${mh}/LICENSE.txt ${mh}/NOTICE DESTINATION licenses/minhook)
foreach(dep apclientpp wswrap)
    install(FILES third_party/${dep}/LICENSE DESTINATION licenses/${dep})
endforeach()
