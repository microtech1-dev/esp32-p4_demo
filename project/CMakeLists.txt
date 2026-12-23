# The following lines of boilerplate have to be in this exact order.
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp32p4_devkit_b)

# components/fatfs is a copy of the ESP-IDF component with FF_FS_EXFAT=1.
# An include-path override does not work: ff.h finds the ffconf.h next to it first.

# IDF 6.1 Bluedroid trips -Werror=stringop-truncation on a 248-byte name copy.
idf_component_get_property(bt_lib bt COMPONENT_LIB)
target_compile_options(${bt_lib} PRIVATE -Wno-error=stringop-truncation)
