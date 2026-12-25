cmake_minimum_required(VERSION 3.20)
project(stm32l432-blink C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXECUTABLE_SUFFIX ".elf")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} -x assembler-with-cpp")

set(STM32_HAL_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/extern/stm32_hal CACHE PATH "Path to STM32 HAL")
set(LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/linker/STM32L432KCUx_FLASH.ld CACHE FILEPATH "Linker script")

# ON for a box with the Mean Well power board: switches the display supplies and watches their OK signal.
# OFF for a display that is always powered; there is no OK signal then.
option(POWER_BOARD "Control the display supplies through the power board" OFF)

# ON: a small loader at the start of flash installs updates that the web app sends. The first
# installation goes over USB (target flash writes both). OFF: one program, updates over USB only.
option(LOADER "Build for updates over WiFi" OFF)

if(NOT EXISTS ${STM32_HAL_ROOT})
    message(FATAL_ERROR "STM32 HAL directory not found at ${STM32_HAL_ROOT}")
endif()

set(HAL_DRIVER_DIR ${STM32_HAL_ROOT}/Drivers/STM32L4xx_HAL_Driver)
set(CMSIS_DEVICE_DIR ${STM32_HAL_ROOT}/Drivers/CMSIS/Device/ST/STM32L4xx)
set(CMSIS_CORE_DIR ${STM32_HAL_ROOT}/Drivers/CMSIS/Include)

if(NOT EXISTS ${HAL_DRIVER_DIR}/Inc/stm32l4xx_hal.h OR NOT EXISTS ${CMSIS_DEVICE_DIR}/Include/stm32l432xx.h)
    message(FATAL_ERROR "Required HAL/CMSIS files are missing in ${STM32_HAL_ROOT}")
endif()

set(HAL_SOURCES
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_cortex.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_rcc.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_rcc_ex.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_flash.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_flash_ex.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_flash_ramfunc.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_pwr.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_pwr_ex.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_gpio.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_uart.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_uart_ex.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_dma.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_dma_ex.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_rtc.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_rtc_ex.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_i2c.c
    ${HAL_DRIVER_DIR}/Src/stm32l4xx_hal_i2c_ex.c
)

set(PROJECT_SOURCES
    src/main.c
    src/rtc_manager.c
    src/bmp180.c
    src/display_power.c
    shared/scenes.c
    shared/link.c
    src/stm32l4xx_it.c
    src/system_stm32l4xx.c
    startup/startup_stm32l432xx.s
)

if(LOADER)
    list(APPEND PROJECT_SOURCES src/update.c src/install.c src/flash_ops.c)
endif()

add_executable(${PROJECT_NAME}
    ${PROJECT_SOURCES}
    ${HAL_SOURCES}
)

target_include_directories(${PROJECT_NAME}
    PRIVATE
        config
        src
        shared
        ${HAL_DRIVER_DIR}/Inc
        ${HAL_DRIVER_DIR}/Inc/Legacy
        ${CMSIS_DEVICE_DIR}/Include
        ${CMSIS_CORE_DIR}
)

target_compile_definitions(${PROJECT_NAME}
    PRIVATE
        USE_HAL_DRIVER
        STM32L432xx
        POWER_BOARD=$<BOOL:${POWER_BOARD}>
        LOADER=$<BOOL:${LOADER}>
)

target_compile_options(${PROJECT_NAME}
    PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard -ffunction-sections -fdata-sections -Wall -Wextra -Wundef -Wshadow -O3 -g3>
        $<$<COMPILE_LANGUAGE:ASM>:-mcpu=cortex-m4 -mthumb>
)

target_link_options(${PROJECT_NAME}
    PRIVATE
        -T${LINKER_SCRIPT}
        -mcpu=cortex-m4
        -mthumb
        -mfpu=fpv4-sp-d16
        -mfloat-abi=hard
        --specs=nano.specs
        --specs=nosys.specs
        -Wl,-Map=$<TARGET_FILE_DIR:${PROJECT_NAME}>/${PROJECT_NAME}.map
        -Wl,--gc-sections
        -Wl,--start-group
        -lc
        -lm
        -lnosys
        -Wl,--end-group
)

if(LOADER)
    # Same addresses as src/flash_map.h
    target_link_options(${PROJECT_NAME} PRIVATE
        -Wl,--defsym=ROM_ORIGIN=0x08004000 -Wl,--defsym=ROM_LENGTH=112K)

    add_executable(loader
        src/loader.c src/install.c src/flash_ops.c shared/link.c startup/startup_stm32l432xx.s)
    target_include_directories(loader PRIVATE src shared ${CMSIS_DEVICE_DIR}/Include ${CMSIS_CORE_DIR})
    target_compile_definitions(loader PRIVATE STM32L432xx)
    target_compile_options(loader PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard -ffunction-sections -fdata-sections -Wall -Wextra -Os -g3>
        $<$<COMPILE_LANGUAGE:ASM>:-mcpu=cortex-m4 -mthumb>)
    target_link_options(loader PRIVATE
        -T${LINKER_SCRIPT} -Wl,--defsym=ROM_ORIGIN=0x08000000 -Wl,--defsym=ROM_LENGTH=16K
        -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
        --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections)
endif()

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -Obinary $<TARGET_FILE:${PROJECT_NAME}> $<TARGET_FILE_DIR:${PROJECT_NAME}>/${PROJECT_NAME}.bin
    COMMAND ${CMAKE_OBJCOPY} -Oihex $<TARGET_FILE:${PROJECT_NAME}> $<TARGET_FILE_DIR:${PROJECT_NAME}>/${PROJECT_NAME}.hex
    COMMENT "Generating binary and ihex images"
)

if(CMAKE_SIZE)
    add_custom_target(${PROJECT_NAME}_size
        COMMAND ${CMAKE_SIZE} --format=berkeley $<TARGET_FILE:${PROJECT_NAME}>
        DEPENDS ${PROJECT_NAME}
    )
endif()

set(STM32_FLASH_TOOL STM32_Programmer_CLI CACHE STRING "Utility used for flashing")
set_property(CACHE STM32_FLASH_TOOL PROPERTY STRINGS STM32_Programmer_CLI stlink)
set(STM32_FLASH_ADDRESS 0x08000000 CACHE STRING "Flash base address")

if(STM32_FLASH_TOOL STREQUAL "stlink")
    set(_flash_command st-flash --reset write $<TARGET_FILE_DIR:${PROJECT_NAME}>/${PROJECT_NAME}.bin ${STM32_FLASH_ADDRESS})
elseif(STM32_FLASH_TOOL STREQUAL "STM32_Programmer_CLI")
    set(_flash_command ${STM32_FLASH_TOOL} -c port=SWD -w $<TARGET_FILE_DIR:${PROJECT_NAME}>/${PROJECT_NAME}.elf ${STM32_FLASH_ADDRESS} -rst)
else()
    message(FATAL_ERROR "Unsupported STM32_FLASH_TOOL: ${STM32_FLASH_TOOL}")
endif()

if(LOADER)
    if(NOT STM32_FLASH_TOOL STREQUAL "STM32_Programmer_CLI")
        message(FATAL_ERROR "LOADER needs STM32_FLASH_TOOL=STM32_Programmer_CLI")
    endif()
    set(_flash_command ${STM32_FLASH_TOOL} -c port=SWD -w $<TARGET_FILE:loader>
        COMMAND ${STM32_FLASH_TOOL} -c port=SWD -w $<TARGET_FILE:${PROJECT_NAME}> -rst)
endif()

add_custom_target(flash
    COMMAND ${_flash_command}
    COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/clear_pempty.cmake
    DEPENDS ${PROJECT_NAME} $<$<BOOL:${LOADER}>:loader>
    COMMENT "Flashing target using ${STM32_FLASH_TOOL}"
    USES_TERMINAL
)

# Temporary UART passthrough (ST-LINK VCP <-> ESP-01) for talking to / flashing the ESP-01.
# Flash with `cmake --build build --target flash-esp-bridge`, re-flash the app with `--target flash`.
add_executable(esp-bridge
    tools/esp_bridge/esp_bridge.c
    src/system_stm32l4xx.c
    startup/startup_stm32l432xx.s
)

target_include_directories(esp-bridge
    PRIVATE
        config
        ${CMSIS_DEVICE_DIR}/Include
        ${CMSIS_CORE_DIR}
)

target_compile_definitions(esp-bridge PRIVATE STM32L432xx)

target_compile_options(esp-bridge
    PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard -ffunction-sections -fdata-sections -Wall -Wextra -O2 -g3>
        $<$<COMPILE_LANGUAGE:ASM>:-mcpu=cortex-m4 -mthumb>
)

target_link_options(esp-bridge
    PRIVATE
        -T${LINKER_SCRIPT}
        -mcpu=cortex-m4
        -mthumb
        -mfpu=fpv4-sp-d16
        -mfloat-abi=hard
        --specs=nano.specs
        --specs=nosys.specs
        -Wl,--gc-sections
)

add_custom_target(flash-esp-bridge
    COMMAND STM32_Programmer_CLI -c port=SWD -w $<TARGET_FILE:esp-bridge> -rst
    COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/clear_pempty.cmake
    DEPENDS esp-bridge
    COMMENT "Flashing ESP-01 UART bridge"
    USES_TERMINAL
)

# ---------------------------------------------------------------------------------------------
# ESP-01 firmware (PlatformIO project in esp01/). See docs/esp01-flashing.md.
#   cmake --build build --target esp01        build the ESP-01 image with PlatformIO
#   cmake --build build --target flash-esp01  bridge -> upload ESP-01 (waits for PROG/RESET) -> app
# ---------------------------------------------------------------------------------------------
set(ESP01_DIR ${CMAKE_CURRENT_SOURCE_DIR}/esp01)
set(ESP01_FIRMWARE ${ESP01_DIR}/.pio/build/esp01_1m/firmware.bin)
set(ESP01_PORT COM3 CACHE STRING "ST-LINK virtual COM port used to reach the ESP-01 through the bridge")
set(ESP01_WAIT_SECONDS 120 CACHE STRING "How long flash-esp01 waits for the ESP-01 bootloader")

find_program(PIO_EXECUTABLE NAMES pio platformio
    HINTS $ENV{USERPROFILE}/.platformio/penv/Scripts $ENV{HOME}/.platformio/penv/bin)
find_package(Python3 COMPONENTS Interpreter)

if(PIO_EXECUTABLE)
    add_custom_target(esp01
        COMMAND ${PIO_EXECUTABLE} run -d ${ESP01_DIR}
        COMMENT "Building ESP-01 firmware with PlatformIO"
        USES_TERMINAL
    )
else()
    message(STATUS "PlatformIO not found: esp01 / flash-esp01 targets disabled")
endif()

if(PIO_EXECUTABLE AND Python3_Interpreter_FOUND)
    # Private venv with a pinned esptool, so nothing is installed into system Python or PlatformIO
    set(ESPTOOL_VENV ${CMAKE_BINARY_DIR}/esptool-venv)
    if(CMAKE_HOST_WIN32)
        set(ESPTOOL_PYTHON ${ESPTOOL_VENV}/Scripts/python.exe)
    else()
        set(ESPTOOL_PYTHON ${ESPTOOL_VENV}/bin/python)
    endif()
    set(ESPTOOL_STAMP ${ESPTOOL_VENV}/.installed)
    add_custom_command(
        OUTPUT ${ESPTOOL_STAMP}
        COMMAND ${Python3_EXECUTABLE} -m venv ${ESPTOOL_VENV}
        COMMAND ${ESPTOOL_PYTHON} -m pip install --quiet -r ${CMAKE_CURRENT_SOURCE_DIR}/tools/esp_bridge/requirements.txt
        COMMAND ${CMAKE_COMMAND} -E touch ${ESPTOOL_STAMP}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/esp_bridge/requirements.txt
        COMMENT "Creating esptool virtualenv"
    )
    add_custom_target(esptool-venv DEPENDS ${ESPTOOL_STAMP})

    add_custom_target(flash-esp01
        COMMAND STM32_Programmer_CLI -c port=SWD -w $<TARGET_FILE:esp-bridge> -rst
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/clear_pempty.cmake
        COMMAND ${ESPTOOL_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/tools/esp_bridge/flash_esp01.py
                --port ${ESP01_PORT} --wait ${ESP01_WAIT_SECONDS} ${ESP01_FIRMWARE}
        COMMAND ${_flash_command}
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/clear_pempty.cmake
        DEPENDS esp-bridge esp01 esptool-venv ${PROJECT_NAME} $<$<BOOL:${LOADER}>:loader>
        COMMENT "Flashing ESP-01 through the STM32 bridge, then restoring the application"
        USES_TERMINAL
    )
endif()
