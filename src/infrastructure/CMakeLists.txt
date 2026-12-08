if(ENABLE_SLOTIPC)
    include("slotipc.cmake")
endif()

# the ssl configuration module, must before Compiler features
add_subdirectory(sslconf)

# Compiler features
include(SetCompilerFeatures)
include(SetPlatformFeatures)
include(SystemInformation)
if (NOT ANDROID)
include(SetCompilerWarnings)
endif()

# import non-boost asio
include("asio.cmake")

# build the base kit first
add_subdirectory(fmt)
add_subdirectory(basekit)

# self-developed desktop input/clipboard abstraction (static, in-process)
if (NOT ANDROID)
add_subdirectory(deskmesh)
endif()

if (NOT ANDROID)
add_subdirectory(logging)
endif()

# network utils
add_subdirectory(netutil)

# rpc module for compat old protocal
# add_subdirectory(zrpc)
