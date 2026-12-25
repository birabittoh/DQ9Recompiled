# Nintendo Switch homebrew: devkitA64 + libnx, with clang for the C code.
#
# The generated banks are 1.5 GB of C. devkitA64's GCC needs minutes for one
# 20 MB shard at -O2; clang takes well under two. C++ stays with devkitA64's
# g++, whose libstdc++ is the only one built for libnx, and it links.
#
# DEVKITPRO names the devkitPro root (default ~/devkitpro, /opt/devkitpro).

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(NDS_SWITCH ON CACHE BOOL "Building for the Nintendo Switch" FORCE)

if(NOT DEFINED ENV{DEVKITPRO})
    if(EXISTS "$ENV{HOME}/devkitpro/libnx")
        set(ENV{DEVKITPRO} "$ENV{HOME}/devkitpro")
    else()
        set(ENV{DEVKITPRO} "/opt/devkitpro")
    endif()
endif()
set(DEVKITPRO "$ENV{DEVKITPRO}")
set(_a64 "${DEVKITPRO}/devkitA64")
set(_portlibs "${DEVKITPRO}/portlibs/switch")
if(NOT EXISTS "${_a64}/bin/aarch64-none-elf-g++" OR
   NOT EXISTS "${DEVKITPRO}/libnx/lib/libnx.a")
    message(FATAL_ERROR "No devkitA64 and libnx under DEVKITPRO=${DEVKITPRO}")
endif()

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER clang)
set(CMAKE_C_COMPILER_TARGET aarch64-none-elf)
set(CMAKE_CXX_COMPILER "${_a64}/bin/aarch64-none-elf-g++")
set(CMAKE_ASM_COMPILER "${_a64}/bin/aarch64-none-elf-gcc")
foreach(_tool AR RANLIB STRIP OBJCOPY NM)
    string(TOLOWER "${_tool}" _name)
    set(CMAKE_${_tool} "${_a64}/bin/aarch64-none-elf-${_name}" CACHE FILEPATH "")
endforeach()

set(_common "-mcpu=cortex-a57+crc+crypto -fPIE -ffunction-sections -fdata-sections -D__SWITCH__")
set(_nx "-isystem ${DEVKITPRO}/libnx/include -isystem ${_portlibs}/include")
# clang has no libc of its own here: devkitA64's newlib.
set(CMAKE_C_FLAGS_INIT "${_common} ${_nx} -isystem ${_a64}/aarch64-none-elf/include")
# -mtp=soft: thread-local storage goes through libnx.
set(CMAKE_CXX_FLAGS_INIT "${_common} -mtp=soft ${_nx}")
set(CMAKE_ASM_FLAGS_INIT "${_common}")
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "-specs=${DEVKITPRO}/libnx/switch.specs -mtp=soft -L${DEVKITPRO}/libnx/lib -L${_portlibs}/lib")

# What the command line gives (SDL3 and Mesa) comes before the portlibs.
list(APPEND CMAKE_FIND_ROOT_PATH "${_portlibs}" "${DEVKITPRO}/libnx")
# Look right under each of those roots.
set(CMAKE_PREFIX_PATH "/")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
