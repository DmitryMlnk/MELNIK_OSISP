cmake_minimum_required(VERSION 3.29)
project(code)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(code main.cpp)

# main.cpp uses GetAdaptersInfo (iphlpapi). With MinGW/GCC, #pragma comment(lib, ...)
# does not link system libs, so we link explicitly here.
if (WIN32)
    target_link_libraries(code PRIVATE iphlpapi)
endif ()
