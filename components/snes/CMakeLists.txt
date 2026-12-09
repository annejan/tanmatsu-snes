# SNES emulator for the badge, as an ESP-IDF component.
#
# The core is the snes9x in Adafruit Retro_Metro (src/machines/snes/core:
# pico-snesPlus's C-only snes9x, ndssfc/CATSFC lineage, tuned on an ESP32-P4),
# built from the unchanged submodule. port/ is the badge: the port functions
# the core calls (port_alloc_*, S9xInitDisplay, S9xReadJoypad...), the frame
# loop, the display, the sound, the keys and the logs.
set(CORE ${CMAKE_CURRENT_LIST_DIR}/retro_metro/src/machines/snes/core)
if(NOT EXISTS ${CORE}/snes_cpuexec.c)
    message(FATAL_ERROR "The Retro_Metro submodule is missing. Run: git submodule update --init")
endif()

# Every .c of the core. snes_sa1cpu.c includes snes_cpuops.c itself, with the
# SA-1's macros; snes_cpuops.c is also built on its own, for the main CPU.
file(GLOB core_srcs ${CORE}/*.c)

set(port_srcs
    port/audio.c
    port/crashlog.c
    port/display.c
    port/panel_refresh.c
    port/profiler.c
    port/sdlog.c
    port/snes_port.c
    port/snes_state.c
    port/superfx_async.c
    port/usb_hid.c
)

idf_component_register(
    SRCS ${core_srcs} ${port_srcs}
    INCLUDE_DIRS port
    PRIV_INCLUDE_DIRS ${CORE}
    PRIV_REQUIRES
        badge-bsp
        badge_hid
        bootloader_support
        esp_driver_i2s
        esp_driver_ppa
        esp_lcd
        esp_mm
        esp_pm
        esp_timer
        esp_system
        fatfs
        freertos
)

# The core's own build settings are in rm_snes_config.h, which every core file
# includes first (RIGHTSHIFT_IS_SAR, FAST_LSB_WORD_ACCESS, NO_ZERO_LUT, S-DD1,
# SPC7110, -O2 and no strict aliasing as a pragma). The core is old C: no
# warnings from it.
set_property(SOURCE ${core_srcs} port/snes_state.c APPEND PROPERTY COMPILE_OPTIONS
    "-w;-O2;-fno-strict-aliasing")

# port/superfx_async.c runs the Super FX on core 1: the calls the core's other
# files make into the GSU go through its wrappers.
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=S9xSuperFXExec,--wrap=FxFlushCache,--wrap=fx_dirtySCBR,--wrap=fx_updateRamBank,--wrap=FxReset")

# port/panel_refresh.c takes the panel's refresh signal for the flip: the
# BSP's registration of the DPI callbacks goes through its wrapper.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_lcd_dpi_panel_register_event_callbacks")

if(NOT SNES_RELEASE)
    # port/crashlog.c keeps the registers of a crash for the next run.
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
endif()
