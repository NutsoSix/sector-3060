# SECTOR 3060 1.10.0 - standalone source build (VST3 + Standalone, Windows).
# Licensed under the GNU AGPLv3 (see LICENSE).
#
# Dependency (not included, see BUILD.md):
#   _tools/JUCE                   JUCE 9.0.1        https://github.com/juce-framework/JUCE
# Included: _tools/NeuralAmpModelerCore (MIT, with Eigen + nlohmann/json).
cmake_minimum_required(VERSION 3.22)
project(SECTOR3060 VERSION 1.10.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(SECTOR3060_JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/_tools/JUCE" CACHE PATH "JUCE source folder")
if(NOT EXISTS "${SECTOR3060_JUCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "JUCE not found at ${SECTOR3060_JUCE_DIR}. See BUILD.md.")
endif()
add_subdirectory("${SECTOR3060_JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE")

# plugins/SECTOR3060 builds the NAM core itself from _tools/NeuralAmpModelerCore.
add_subdirectory(plugins/SECTOR3060)
