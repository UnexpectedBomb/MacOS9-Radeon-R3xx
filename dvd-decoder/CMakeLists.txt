cmake_minimum_required(VERSION 3.13)
project(ATIIDCTStandin C)

# ATI IDCT Stand-in: a CFM import library named "ATI IDCT" that reconstructs and shows Apple DVD Player's pictures on
# the CPU (ati_idct.c, mpeg_core.c). Two fragments from the same sources:
#   ati_idct.pef          the stand-in
#   ati_idct_diag.pef     the same with -DATI_IDCT_CAPTURE: records every picture call into "ATI IDCT Capture" for
#                         host/replay.c. QEMU ONLY, never shipped.
# The Rez packing (cfrg + vers, PEF in the data fork) is build-ati-idct.sh's.
#
#   cmake -B build -DCMAKE_TOOLCHAIN_FILE=$HOME/Retro68-build/toolchain/powerpc-apple-macos/cmake/retroppc.toolchain.cmake
#   cmake --build build --target ati_idct_pefs

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED TRUE)
# the shared tools: scripts/ at the top of the repository, in the first folder above this one that has it
set(TOP ${CMAKE_CURRENT_SOURCE_DIR})
while(NOT EXISTS ${TOP}/scripts/patch-pef-initterm.py)
    get_filename_component(UP ${TOP} DIRECTORY)
    if(UP STREQUAL TOP)
        message(FATAL_ERROR "no scripts/patch-pef-initterm.py in any folder above this one")
    endif()
    set(TOP ${UP})
endwhile()
set(INITTERM ${TOP}/scripts/patch-pef-initterm.py)

foreach(V ATIIDCT ATIIDCTDiag)
    add_library(${V} SHARED ati_idct.c mpeg_core.c)
    target_compile_options(${V} PRIVATE -Wall -Wextra -Wno-multichar -Wno-unused-parameter -O2)
    # ⚠ CMake does not see a dependency on the .exp file through LINK_FLAGS: LINK_DEPENDS makes an edit to it relink.
    set_target_properties(${V} PROPERTIES
        LINK_FLAGS "-Wl,-bE:${CMAKE_CURRENT_SOURCE_DIR}/ati_idct.exp"
        LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ati_idct.exp")
    target_link_libraries(${V} DriverServicesLib InterfaceLib)
endforeach()
target_compile_definitions(ATIIDCTDiag PRIVATE ATI_IDCT_CAPTURE=1)

add_custom_command(OUTPUT ati_idct.pef
    COMMAND ${MAKE_PEF} libATIIDCT.so -o ati_idct.pef
    COMMAND /usr/bin/env python3 -I ${INITTERM} ati_idct.pef LIBRARY_Init LIBRARY_Close
    DEPENDS ATIIDCT ${INITTERM}
    COMMENT "MakePEF + init/term -> ati_idct.pef")
add_custom_command(OUTPUT ati_idct_diag.pef
    COMMAND ${MAKE_PEF} libATIIDCTDiag.so -o ati_idct_diag.pef
    COMMAND /usr/bin/env python3 -I ${INITTERM} ati_idct_diag.pef LIBRARY_Init LIBRARY_Close
    DEPENDS ATIIDCTDiag ${INITTERM}
    COMMENT "MakePEF + init/term -> ati_idct_diag.pef")
add_custom_target(ati_idct_pefs ALL DEPENDS ati_idct.pef ati_idct_diag.pef)
