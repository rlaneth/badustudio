# CMake toolchain file for ARMv7 cross-compilation

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

# Specify the cross compiler
# Adjust these paths based on your toolchain installation
set(CROSS_COMPILER_PREFIX "arm-linux-gnueabihf")

set(CMAKE_C_COMPILER ${CROSS_COMPILER_PREFIX}-gcc)
set(CMAKE_CXX_COMPILER ${CROSS_COMPILER_PREFIX}-g++)

# Where to find the target environment
# Update this to point to your sysroot/rootfs
set(CMAKE_FIND_ROOT_PATH /usr/${CROSS_COMPILER_PREFIX})

# Search for programs in the build host directories
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)

# Search for libraries and headers in the target directories
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Compiler flags for ARMv7
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -march=armv7-a -mfpu=neon -mfloat-abi=hard")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=armv7-a -mfpu=neon -mfloat-abi=hard")

# Optional: Qt-specific paths for cross-compilation
# Uncomment and adjust if Qt is installed in a custom location
# set(Qt5_DIR /path/to/qt5/armv7/lib/cmake/Qt5)
# set(Qt6_DIR /path/to/qt6/armv7/lib/cmake/Qt6)
