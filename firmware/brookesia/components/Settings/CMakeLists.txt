set(PROJ_SRC ${CMAKE_CURRENT_LIST_DIR})

file(GLOB_RECURSE PROJ_SRCS_C ${PROJ_SRC}/*.c)
file(GLOB_RECURSE PROJ_SRCS_CPP ${PROJ_SRC}/*.cpp)

# The vendor logo bitmap is no longer used: the About page draws the
# "Microtech" brand badge with LVGL objects, so drop the asset from the build.
list(FILTER PROJ_SRCS_C EXCLUDE REGEX "/assets/logo\\.c$")

idf_component_register(
    SRCS  ${PROJ_SRCS_C} ${PROJ_SRCS_CPP}
    INCLUDE_DIRS ${PROJ_SRC}
    REQUIRES esp32_p4_platform driver esp_wifi esp_wifi_remote esp_hosted bt lwip bsp_extra esp_eth esp_driver_gpio ip101
)

set_source_files_properties(
    ${PROJ_SRCS_CPP}
    PROPERTIES
        COMPILE_FLAGS "-Wno-missing-field-initializers"
)
