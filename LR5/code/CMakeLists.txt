cmake_minimum_required(VERSION 3.29)
project(code LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(client1 client.cpp)
add_executable(client2 client.cpp)

add_executable(server server.cpp)

if (WIN32)
    # Winsock (WinAPI sockets). Required for MinGW/Clang toolchains;
    # MSVC may also link it via #pragma comment, but CMake linkage is portable.
    target_link_libraries(client1 PRIVATE ws2_32)
    target_link_libraries(client2 PRIVATE ws2_32)
    target_link_libraries(server PRIVATE ws2_32)
endif ()
