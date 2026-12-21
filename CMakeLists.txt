cmake_minimum_required(VERSION 3.21)
project(IndependentTether VERSION 2.0.45 LANGUAGES CXX)

if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Build with MSVC for Win32.")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(/W4 /WX /permissive-)

set(JC2_COMPOSITION_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../Asset Composition/sdk" CACHE PATH "Asset Composition SDK")
add_library(IndependentTether MODULE src/Plugin.cpp src/RetractionAudio.cpp)
include("${JC2_COMPOSITION_SDK}/JC2Logging.cmake")
target_compile_definitions(IndependentTether PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
    JC2_TETHER_VERSION="${PROJECT_VERSION}")
target_link_options(IndependentTether PRIVATE "/PDBALTPATH:IndependentTether.pdb")
set_target_properties(IndependentTether PROPERTIES SUFFIX ".asi")
install(TARGETS IndependentTether LIBRARY DESTINATION .)
install(FILES LICENSE DESTINATION . RENAME IndependentTether-License.txt)
install(FILES JC2MapViewer-License.txt DESTINATION . RENAME IndependentTether-MapViewer-License.txt)
install(FILES independent-tether.jc2mod.json DESTINATION AssetComposition/mods)

include(CTest)
if(BUILD_TESTING)
    add_executable(WireListTests tests/WireListTests.cpp)
    target_include_directories(WireListTests PRIVATE src)
    add_test(NAME WireListTests COMMAND WireListTests)

    add_executable(RetractionTests tests/RetractionTests.cpp)
    target_include_directories(RetractionTests PRIVATE src)
    add_test(NAME RetractionTests COMMAND RetractionTests)

    add_executable(PlayerLookupTests tests/PlayerLookupTests.cpp)
    target_include_directories(PlayerLookupTests PRIVATE src)
    add_test(NAME PlayerLookupTests COMMAND PlayerLookupTests)

    add_executable(ReelWeaponsTests tests/ReelWeaponsTests.cpp src/RetractionAudio.cpp)
    target_include_directories(ReelWeaponsTests PRIVATE "${JC2_COMPOSITION_SDK}")
    target_compile_definitions(ReelWeaponsTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
        JC2_TETHER_VERSION="${PROJECT_VERSION}")
    add_test(NAME ReelWeaponsTests COMMAND ReelWeaponsTests)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/../Asset Composition/sdk/JC2Settings.cmake")
jc2_install_settings("${CMAKE_CURRENT_SOURCE_DIR}/jc2.independent-tether.jc2settings.json")
