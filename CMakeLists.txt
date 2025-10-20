cmake_minimum_required(VERSION 3.16)
project(BadUStudio VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Source files
set(SOURCES
    src/main.cpp
    src/framebuffer.cpp
    src/image_scaler.cpp
)

set(HEADERS
    src/framebuffer.h
    src/image_scaler.h
)

# Create executable
add_executable(${PROJECT_NAME} ${SOURCES} ${HEADERS})

# Add external libraries include path
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/external)

# Link pthread for timing
find_package(Threads REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads)

# For cross-compilation: fully static to avoid version mismatches
if(CMAKE_CROSSCOMPILING)
    target_link_options(${PROJECT_NAME} PRIVATE -static)
endif()

# Installation
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin
)
