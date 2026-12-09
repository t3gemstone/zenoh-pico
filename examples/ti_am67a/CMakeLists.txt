# CMake build for zenoh-pico T3 Gemstone O1 / TI AM67A examples
#
# Included by examples/CMakeLists.txt when ZP_PLATFORM == "ti_am67a".
# MCU_PLUS_SDK_PATH is already resolved by cmake/platforms/ti_am67a.cmake.
#
# SysConfig files are generated automatically when SYSCONFIG_CLI is found or
# set on the command line.  If not found, pre-generated files in syscfg/ are
# used (e.g. committed by the developer after running SysConfig manually).
#
# Explicit override:
#   cmake ... -DSYSCONFIG_CLI=/opt/ti/sysconfig_1.26.2/sysconfig_cli.sh

# ---- IPC mode option --------------------------------------------------------
#
# -DZENOH_TI_AM67A_IPC=ON   : Use RPMsg IPC transport instead of CPSW Ethernet.
#                              Ethernet frames travel over the VRING shared-memory
#                              channel to the Linux A53 core.  No CPSW hardware or
#                              UDMA is required.
#
# When ON:
#   - examples link against lwip + lwip_contrib only (no enet_cpsw / lwipif_cpsw)
#   - zenoh_net_init_rpmsg.c replaces zenoh_net_init.c
#   - rpmsg_lwip_netif.c provides the custom lwIP netif
#   - SysConfig is generated from example_ipc.syscfg (no CPSW, only IPC module)
#
# On Linux, load the rpmsg_net kernel module from tools/rpmsg_net/:
#   sudo insmod rpmsg_net.ko
#   sudo ip addr add 192.168.200.2/30 dev rpmsg0
#   sudo ip link set rpmsg0 up
#
option(ZENOH_TI_AM67A_IPC
    "Use RPMsg IPC transport instead of CPSW Ethernet on TI AM67A" OFF)

# ---- SDK pre-built library targets ------------------------------------------
set(_SDK_SRC "${MCU_PLUS_SDK_PATH}/source")

macro(_import_sdk_lib _alias _path)
    add_library(${_alias} STATIC IMPORTED GLOBAL)
    set_target_properties(${_alias} PROPERTIES IMPORTED_LOCATION "${_path}")
endmacro()

_import_sdk_lib(ti_am67a_sdk::freertos
    "${_SDK_SRC}/kernel/freertos/lib/freertos.j722s.r5f.ti-arm-clang.release.lib")
_import_sdk_lib(ti_am67a_sdk::drivers
    "${_SDK_SRC}/drivers/lib/drivers.j722s.main-r5f.ti-arm-clang.release.lib")
_import_sdk_lib(ti_am67a_sdk::board
    "${_SDK_SRC}/board/lib/board.j722s.r5f.ti-arm-clang.release.lib")
_import_sdk_lib(ti_am67a_sdk::enet_cpsw
    "${_SDK_SRC}/networking/enet/lib/enet-cpsw.j722s.r5f.ti-arm-clang.release.lib")
_import_sdk_lib(ti_am67a_sdk::lwipif_cpsw
    "${_SDK_SRC}/networking/enet/lib/lwipif-cpsw-freertos.j722s.r5f.ti-arm-clang.release.lib")
_import_sdk_lib(ti_am67a_sdk::lwip
    "${_SDK_SRC}/networking/lwip/lib/lwip-freertos.j722s.r5f.ti-arm-clang.release.lib")
_import_sdk_lib(ti_am67a_sdk::lwip_contrib
    "${_SDK_SRC}/networking/lwip/lib/lwip-contrib-freertos.j722s.r5f.ti-arm-clang.release.lib")

# ---- SysConfig setup --------------------------------------------------------
if(ZENOH_TI_AM67A_IPC)
    set(_SYSCFG_DIR    "${CMAKE_CURRENT_SOURCE_DIR}/syscfg_ipc")
    set(_SYSCFG_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/example_ipc.syscfg")
else()
    set(_SYSCFG_DIR    "${CMAKE_CURRENT_SOURCE_DIR}/syscfg")
    set(_SYSCFG_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/example.syscfg")
endif()

# Canonical set of files SysConfig generates — identical for both IPC and CPSW modes.
# In IPC mode the ti_enet_* files are generated as empty stubs (no includes, no code)
# so they compile safely without enet headers and produce empty object files.
# The IPC init code lives in ti_drivers_config.c (VRING memory, RPMessage resource table).
set(_SYSCFG_ALL_SRCS
    "${_SYSCFG_DIR}/ti_enet_lwipif.c"
    "${_SYSCFG_DIR}/ti_enet_config.c"
    "${_SYSCFG_DIR}/ti_enet_open_close.c"
    "${_SYSCFG_DIR}/ti_enet_init.c"
    "${_SYSCFG_DIR}/ti_enet_dma_init.c"
    "${_SYSCFG_DIR}/ti_enet_soc.c"
    "${_SYSCFG_DIR}/ti_drivers_config.c"
    "${_SYSCFG_DIR}/ti_drivers_open_close.c"
    "${_SYSCFG_DIR}/ti_board_config.c"
    "${_SYSCFG_DIR}/ti_board_open_close.c"
    "${_SYSCFG_DIR}/ti_dpl_config.c"
    "${_SYSCFG_DIR}/ti_pinmux_config.c"
    "${_SYSCFG_DIR}/ti_power_clock_config.c"
)
set(_SYSCFG_ALL_HDRS
    "${_SYSCFG_DIR}/ti_enet_lwipif.h"
    "${_SYSCFG_DIR}/ti_enet_config.h"
    "${_SYSCFG_DIR}/ti_enet_open_close.h"
    "${_SYSCFG_DIR}/ti_enet_dma_init.h"
    "${_SYSCFG_DIR}/ti_dpl_config.h"
    "${_SYSCFG_DIR}/ti_drivers_config.h"
    "${_SYSCFG_DIR}/ti_drivers_open_close.h"
    "${_SYSCFG_DIR}/ti_board_config.h"
    "${_SYSCFG_DIR}/ti_board_open_close.h"
)
set(_SYSCFG_ALL_OUTPUTS ${_SYSCFG_ALL_HDRS} ${_SYSCFG_ALL_SRCS})

# ---- Locate SysConfig CLI ---------------------------------------------------
find_program(SYSCONFIG_CLI
    NAMES sysconfig_cli.sh
    HINTS
        ENV SYSCONFIG_PATH
        /opt/ti/sysconfig_1.28.0
        /opt/ti/sysconfig_1.26.2
        /opt/ti/sysconfig_1.26.1
        /opt/ti/sysconfig_1.26.0
        /opt/ti/sysconfig
    PATH_SUFFIXES "."
    DOC "Path to TI SysConfig CLI (sysconfig_cli.sh). Set -DSYSCONFIG_CLI=... to override."
)

set(_SYSCFG_PRODUCT "${MCU_PLUS_SDK_PATH}/.metadata/product.json")

if(SYSCONFIG_CLI AND EXISTS "${_SYSCFG_PRODUCT}")
    message(STATUS "SysConfig CLI : ${SYSCONFIG_CLI}")
    message(STATUS "SysConfig will generate files into ${_SYSCFG_DIR}")

    if(ZENOH_TI_AM67A_IPC)
        # IPC mode: no CPSW, no patch needed
        add_custom_command(
            OUTPUT  ${_SYSCFG_ALL_OUTPUTS}
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_SYSCFG_DIR}"
            COMMAND "${SYSCONFIG_CLI}"
                    -s "${_SYSCFG_PRODUCT}"
                    -o "${_SYSCFG_DIR}"
                    "${_SYSCFG_SCRIPT}"
            DEPENDS "${_SYSCFG_SCRIPT}"
            COMMENT "Running SysConfig CLI for ti_am67a IPC examples"
            VERBATIM
        )
    else()
        set(_PATCH_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/patch_ti_enet_init.py")
        add_custom_command(
            OUTPUT  ${_SYSCFG_ALL_OUTPUTS}
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_SYSCFG_DIR}"
            COMMAND "${SYSCONFIG_CLI}"
                    -s "${_SYSCFG_PRODUCT}"
                    -o "${_SYSCFG_DIR}"
                    "${_SYSCFG_SCRIPT}"
            # Patch the generated ti_enet_init.c: const struct in static initializer
            # is not valid C (tiarmclang enforces this). Move the assignment to runtime.
            COMMAND ${CMAKE_COMMAND} -E env python3
                    "${_PATCH_SCRIPT}"
                    "${_SYSCFG_DIR}/ti_enet_init.c"
            DEPENDS "${_SYSCFG_SCRIPT}" "${_PATCH_SCRIPT}"
            COMMENT "Running SysConfig CLI for ti_am67a examples"
            VERBATIM
        )
    endif()

    set(_SYSCFG_SRCS ${_SYSCFG_ALL_SRCS})
    add_custom_target(ti_am67a_syscfg DEPENDS ${_SYSCFG_ALL_OUTPUTS})
else()
    if(NOT SYSCONFIG_CLI)
        message(WARNING
            "\n[ti_am67a] SysConfig CLI not found.\n"
            "  Install SysConfig >= 1.26.2 and set:\n"
            "    -DSYSCONFIG_CLI=/opt/ti/sysconfig_<ver>/sysconfig_cli.sh\n"
            "  or set env var SYSCONFIG_PATH=/opt/ti/sysconfig_<ver>\n"
            "  Falling back to pre-generated files in '${_SYSCFG_DIR}'.\n")
    endif()

    # Collect whichever generated files already exist (manual run)
    set(_SYSCFG_SRCS "")
    foreach(_sc IN LISTS _SYSCFG_ALL_SRCS)
        if(EXISTS "${_sc}")
            list(APPEND _SYSCFG_SRCS "${_sc}")
        endif()
    endforeach()

    if(NOT EXISTS "${_SYSCFG_DIR}/ti_enet_lwipif.h")
        message(WARNING
            "\n[ti_am67a] SysConfig-generated headers not found in '${_SYSCFG_DIR}'.\n"
            "  Examples will not compile until SysConfig is run.\n"
            "  See examples/ti_am67a/README.md for instructions.\n")
    endif()

    add_custom_target(ti_am67a_syscfg)  # empty placeholder so dependencies resolve
endif()

# ---- Linker command file ----------------------------------------------------
if(ZENOH_TI_AM67A_IPC)
    set(_LINKER_CMD "${CMAKE_CURRENT_SOURCE_DIR}/linker/main_r5fss0-0_ipc.cmd.ld")
else()
    set(_LINKER_CMD "${CMAKE_CURRENT_SOURCE_DIR}/linker/main_r5fss0-0.cmd.ld")
endif()

# ---- QUIC (optional) ---------------------------------------------------------
#
# With zenoh-pico built with -DZ_FEATURE_LINK_QUIC=1, -DZENOH_QUIC=ON makes the
# examples connect to zenohd over QUIC. ZENOH_QUIC_CA_FILE is the root CA (PEM)
# that signed the zenohd certificate; it is built into the firmware.
set(_ZENOH_QUIC_DEFAULT OFF)
if(Z_FEATURE_LINK_QUIC)
    set(_ZENOH_QUIC_DEFAULT ON)
endif()
option(ZENOH_QUIC "Examples connect to zenohd over QUIC" ${_ZENOH_QUIC_DEFAULT})
set(ZENOH_QUIC_CA_FILE "" CACHE FILEPATH "Root CA (PEM) of the zenohd QUIC certificate")
set(ZENOH_QUIC_HEAP_SIZE "0x80000" CACHE STRING "C library heap with QUIC (ngtcp2, picotls, Mbed TLS)")
if(ZENOH_QUIC)
    if(NOT Z_FEATURE_LINK_QUIC)
        message(FATAL_ERROR "ZENOH_QUIC needs zenoh-pico built with -DZ_FEATURE_LINK_QUIC=1")
    endif()
    if(NOT ZENOH_TI_AM67A_IPC)
        message(STATUS "ZENOH_QUIC without IPC: set ZENOH_ROUTER_LOCATOR to the quic/ locator of zenohd")
    endif()
    if(NOT EXISTS "${ZENOH_QUIC_CA_FILE}")
        message(FATAL_ERROR "ZENOH_QUIC: set ZENOH_QUIC_CA_FILE to the root CA (PEM) of the zenohd certificate")
    endif()
    # base64 of the PEM file, as zenoh's root_ca_certificate_base64.
    execute_process(COMMAND base64 -w0 "${ZENOH_QUIC_CA_FILE}"
                    OUTPUT_VARIABLE _quic_ca_b64 RESULT_VARIABLE _quic_ca_rc)
    if(NOT _quic_ca_rc EQUAL 0)
        message(FATAL_ERROR "ZENOH_QUIC: base64 failed on ${ZENOH_QUIC_CA_FILE}")
    endif()
    set(_ZENOH_QUIC_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/quic")
    file(WRITE "${_ZENOH_QUIC_GEN_DIR}/zenoh_quic_ca.h.tmp"
         "/* Generated from ${ZENOH_QUIC_CA_FILE} */\n"
         "#define ZENOH_QUIC_CA_BASE64 \"${_quic_ca_b64}\"\n")
    configure_file("${_ZENOH_QUIC_GEN_DIR}/zenoh_quic_ca.h.tmp" "${_ZENOH_QUIC_GEN_DIR}/zenoh_quic_ca.h" COPYONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ZENOH_QUIC_CA_FILE}")
    message(STATUS "ZENOH_QUIC: examples use QUIC, CA ${ZENOH_QUIC_CA_FILE}, heap ${ZENOH_QUIC_HEAP_SIZE}")
endif()

# ---- Helper: create one example executable ----------------------------------
#
# add_ti_am67a_example(<name> <main_src>)
#
function(add_ti_am67a_example _name _main_src)
    if(ZENOH_TI_AM67A_IPC)
        # IPC mode: use RPMsg netif, no CPSW stub
        set(_net_srcs
            ${CMAKE_CURRENT_SOURCE_DIR}/common/zenoh_net_init_rpmsg.c
            ${CMAKE_CURRENT_SOURCE_DIR}/common/rpmsg_lwip_netif.c
        )
    else()
        # Default CPSW Ethernet mode
        set(_net_srcs
            ${CMAKE_CURRENT_SOURCE_DIR}/common/zenoh_net_init.c
            ${CMAKE_CURRENT_SOURCE_DIR}/common/enet_board_stub.c
        )
    endif()

    if(ZENOH_QUIC)
        list(APPEND _net_srcs ${CMAKE_CURRENT_SOURCE_DIR}/common/zenoh_quic_platform.c)
    endif()

    add_executable(${_name}
        ${_main_src}
        ${_net_srcs}
        ${_SYSCFG_SRCS}
    )
    if(ZENOH_QUIC)
        target_compile_definitions(${_name} PRIVATE ZENOH_QUIC)
        target_include_directories(${_name} PRIVATE "${_ZENOH_QUIC_GEN_DIR}")
    endif()

    add_dependencies(${_name} ti_am67a_syscfg)

    set_property(TARGET ${_name} PROPERTY C_STANDARD 11)
    set_property(TARGET ${_name} PROPERTY SUFFIX ".out")

    if(ZENOH_TI_AM67A_IPC)
        target_compile_definitions(${_name} PRIVATE
            SOC_J722S
            BUILD_MAIN_R5F
            ZENOH_TI_AM67A
            ZENOH_TI_AM67A_IPC
        )
    else()
        target_compile_definitions(${_name} PRIVATE
            SOC_J722S
            BUILD_MAIN_R5F
            ZENOH_TI_AM67A
        )
    endif()

    if(ZENOH_TI_AM67A_IPC)
        # IPC mode: only lwIP stack, no CPSW enet headers
        target_include_directories(${_name} PRIVATE
            ${ZP_PLATFORM_INCLUDE_DIRS}
            ${_SYSCFG_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/common
        )
        target_link_libraries(${_name} PRIVATE
            zenohpico::lib
            ti_am67a_sdk::lwip
            ti_am67a_sdk::lwip_contrib
            ti_am67a_sdk::drivers
            ti_am67a_sdk::board
            ti_am67a_sdk::freertos
        )
    else()
        # CPSW Ethernet mode: extra enet/lwipif headers needed by SysConfig files
        set(_ENET_ROOT "${MCU_PLUS_SDK_PATH}/source/networking/enet")
        target_include_directories(${_name} PRIVATE
            ${ZP_PLATFORM_INCLUDE_DIRS}
            ${_SYSCFG_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/common
            "${_ENET_ROOT}/core/include"
            "${_ENET_ROOT}/core/include/core"
            "${_ENET_ROOT}/core/include/phy"
            "${_ENET_ROOT}/core/utils/include"
            "${_ENET_ROOT}/core/lwipif/inc"
            "${_ENET_ROOT}/core"
            "${_ENET_ROOT}/hw_include"
            "${MCU_PLUS_SDK_PATH}/source/board/ethphy/enet/rtos_drivers/include"
            "${_ENET_ROOT}/soc/k3/j722s"
            "${_ENET_ROOT}"
        )
        target_link_libraries(${_name} PRIVATE
            zenohpico::lib
            ti_am67a_sdk::lwipif_cpsw
            ti_am67a_sdk::lwip
            ti_am67a_sdk::lwip_contrib
            ti_am67a_sdk::enet_cpsw
            ti_am67a_sdk::drivers
            ti_am67a_sdk::board
            ti_am67a_sdk::freertos
        )
    endif()

    target_link_options(${_name} PRIVATE
        -Wl,--diag_suppress=10063
        -Wl,--priority
        -Wl,--ram_model
        -Wl,--reread_libs
        ${_LINKER_CMD}
    )
    if(ZENOH_QUIC)
        # After the linker command file: overrides its --heap_size.
        target_link_options(${_name} PRIVATE -Wl,--heap_size=${ZENOH_QUIC_HEAP_SIZE})
    endif()

    add_dependencies(examples ${_name})
endfunction()

# ---- IDL code generation (msg/example.idl → msg/example.h) -----------------
set(_IDL_SCRIPT  "${CMAKE_CURRENT_SOURCE_DIR}/idlc.py")
set(_IDL_SRC     "${CMAKE_CURRENT_SOURCE_DIR}/msg/example.idl")
set(_IDL_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/msg")
set(_IDL_HDR     "${_IDL_OUT_DIR}/example.h")

add_custom_command(
    OUTPUT  "${_IDL_HDR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_IDL_OUT_DIR}"
    COMMAND ${CMAKE_COMMAND} -E env python3
            "${_IDL_SCRIPT}"
            --idl     "${_IDL_SRC}"
            --output  "${_IDL_OUT_DIR}"
            --language c
            --no-packed
            --zenoh
    DEPENDS "${_IDL_SRC}" "${_IDL_SCRIPT}"
    COMMENT "idlc: generating msg/example.h from msg/example.idl"
    VERBATIM
)
add_custom_target(ti_am67a_idl_gen DEPENDS "${_IDL_HDR}")

# ---- Example targets --------------------------------------------------------
add_ti_am67a_example(z_pub       z_pub.c)
add_ti_am67a_example(z_sub       z_sub.c)
add_ti_am67a_example(z_pubsub    z_pubsub.c)
add_ti_am67a_example(z_put       z_put.c)
add_ti_am67a_example(z_pull      z_pull.c)
add_ti_am67a_example(z_scout     z_scout.c)
add_ti_am67a_example(z_queryable z_queryable.c)
add_ti_am67a_example(z_get       z_get.c)
add_ti_am67a_example(z_discover  z_discover.c)

# z_multiboard: one firmware per board, each with its own node name
# (key expressions t3/<name>/r5f/...). See README.md, "Several boards".
set(ZENOH_NODE_NAME "o1" CACHE STRING "Node name of this board in z_multiboard key expressions")
add_ti_am67a_example(z_multiboard z_multiboard.c)
target_compile_definitions(z_multiboard PRIVATE ZENOH_NODE_NAME="${ZENOH_NODE_NAME}")
add_ti_am67a_example(z_node      z_node.c)

add_dependencies(z_node ti_am67a_idl_gen)
target_include_directories(z_node PRIVATE "${_IDL_OUT_DIR}")
