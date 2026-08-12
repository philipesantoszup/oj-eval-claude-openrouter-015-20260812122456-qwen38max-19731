cmake_minimum_required(VERSION 3.10)
project(problem015 CXX)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(code main.cpp)
target_compile_options(code PRIVATE -O2 -Wall)
