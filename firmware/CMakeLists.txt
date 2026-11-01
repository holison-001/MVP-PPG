cmake_minimum_required(VERSION 3.20)
project(mvp_ppg_firmware VERSION 0.1.0 LANGUAGES C ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# 실물 검증 전에는 프로파일과 LED 허용 상한을 모두 0으로 유지한다.
set(PPG_QUALIFIED_PROFILE_MASK "0" CACHE STRING "실물 검증된 프로파일 비트마스크(0..7)")
set(PPG_LED_CODE_LIMIT "0" CACHE STRING "실물 검증된 LED 전류 코드 상한(0..255)")
if(NOT PPG_QUALIFIED_PROFILE_MASK MATCHES "^[0-9]+$" OR
   PPG_QUALIFIED_PROFILE_MASK GREATER 7)
    message(FATAL_ERROR "PPG_QUALIFIED_PROFILE_MASK는 0..7 정수여야 합니다")
endif()
if(NOT PPG_LED_CODE_LIMIT MATCHES "^[0-9]+$" OR PPG_LED_CODE_LIMIT GREATER 255)
    message(FATAL_ERROR "PPG_LED_CODE_LIMIT는 0..255 정수여야 합니다")
endif()

add_executable(mvp_ppg
    src/main.c
    src/ppg_app.c
    src/ppg_protocol.c
    src/maxm86161.c
    platform/stm32c011.c
    platform/libc_support.c
    vendor/stm32c0/Source/system_stm32c0xx.c
    vendor/stm32c0/Source/startup_stm32c011xx.s
)
set_target_properties(mvp_ppg PROPERTIES SUFFIX .elf)
target_include_directories(mvp_ppg PRIVATE include vendor/stm32c0/Include vendor/cmsis/Include)
target_compile_definitions(mvp_ppg PRIVATE STM32C011xx HSI_VALUE=48000000U
    MAXM86161_QUALIFIED_PROFILE_MASK=${PPG_QUALIFIED_PROFILE_MASK}
    MAXM86161_LED_CODE_LIMIT=${PPG_LED_CODE_LIMIT}
)
target_compile_options(mvp_ppg PRIVATE
    -mcpu=cortex-m0plus -mthumb -mfloat-abi=soft
    -Os -g3 -ffunction-sections -fdata-sections -fno-common
    -Wall -Wextra -Werror -Wshadow -Wconversion -Wstrict-prototypes
    $<$<COMPILE_LANGUAGE:C>:-fstack-usage>
)
target_link_options(mvp_ppg PRIVATE
    -mcpu=cortex-m0plus -mthumb -mfloat-abi=soft -nostartfiles
    --specs=nano.specs --specs=nosys.specs
    -T${CMAKE_CURRENT_SOURCE_DIR}/platform/stm32c011f6.ld
    -Wl,--gc-sections,-Map=${CMAKE_CURRENT_BINARY_DIR}/mvp_ppg.map,--print-memory-usage
)
target_link_libraries(mvp_ppg PRIVATE c gcc nosys)
add_custom_command(TARGET mvp_ppg POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O ihex $<TARGET_FILE:mvp_ppg> ${CMAKE_CURRENT_BINARY_DIR}/mvp_ppg.hex
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:mvp_ppg> ${CMAKE_CURRENT_BINARY_DIR}/mvp_ppg.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:mvp_ppg>
    VERBATIM
)
