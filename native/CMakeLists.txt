cmake_minimum_required(VERSION 3.22)
project(ffhelper CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(ffhelper src/main.cpp)
target_link_libraries(ffhelper log)
