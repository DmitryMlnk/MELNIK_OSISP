cmake_minimum_required(VERSION 3.29)
project(osisp_lab3_pipeline LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(pipeline pipeline.cpp)

target_compile_definitions(pipeline PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
