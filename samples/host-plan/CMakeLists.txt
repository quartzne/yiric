cmake_minimum_required(VERSION 3.20)
project(yiri_host_plan_sample LANGUAGES CXX)

find_package(yiri CONFIG REQUIRED)

add_executable(yiri_host_plan main.cpp)
target_link_libraries(yiri_host_plan PRIVATE yiri::manifest)
