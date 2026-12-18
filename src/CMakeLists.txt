cmake_minimum_required(VERSION 3.16)

project(ScreenLed LANGUAGES CXX)

cmake_policy(SET CMP0074 NEW)

set(CMAKE_PREFIX_PATH "D:/Ohjelmat/QT/6.10/6.11.0/msvc2022_64")

option(GUI "Build GUI instead of CLI" ON)
if(GUI)
    add_subdirectory(ScreenLedGUI)
else()
    add_subdirectory(ScreenLedCLI)
endif()