cmake_minimum_required(VERSION 3.16)
project(audio_share_client LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_executable(audio-share-client
    src/main.cpp
    src/net_client.cpp
    src/player.cpp
    src/protocol.cpp
)

target_include_directories(audio-share-client PRIVATE src)

find_package(Threads REQUIRED)
target_link_libraries(audio-share-client PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(audio-share-client PRIVATE -Wall -Wextra)
endif()

install(TARGETS audio-share-client RUNTIME DESTINATION bin)
