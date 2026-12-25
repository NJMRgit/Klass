cmake_minimum_required(VERSION 3.16)

# One Plasma style ("klass") replaces the old opaque-only "klass-opaque" style:
#   widgets/ + dialogs/  glass/translucent, colour-scheme following
#   translucent/         extra transparent (Background Contrast/blur active)
#   solid/               opaque (Opaque/Adaptive panel, maximised window)
#   opaque/              opaque (non-compositing)
# The SVG sources in this directory are kept at the canonical radius 20 / glass
# auto.  To install corners matched to the current KWin Round-Corners setting,
# generate the theme with tools/theme-desktoptheme.py (see --install-dir):
#
#   python3 ../../tools/theme-desktoptheme.py \
#       --install-dir ~/.local/share/plasma/desktoptheme/klass
#
# CMake can also invoke that generator directly:
#   -DKLASS_DESKTOP_THEME_GENERATE=ON -DKLASS_DESKTOP_THEME_RADIUS=12
set(PROJECT_NAMESPACE klass)
set(PACKAGE_INSTALL_DATADIR ${KDE_INSTALL_DATADIR}/plasma/desktoptheme)

option(KLASS_DESKTOP_THEME_GENERATE
       "Generate the Klass Plasma style with tools/theme-desktoptheme.py" OFF)
set(KLASS_DESKTOP_THEME_RADIUS "20" CACHE STRING
    "Corner radius (logical px) used when generating the Plasma style")
set(KLASS_DESKTOP_THEME_SOURCE_TOOL
    "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/theme-desktoptheme.py"
    CACHE FILEPATH "Path to tools/theme-desktoptheme.py")

if(KLASS_DESKTOP_THEME_GENERATE)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    if(NOT EXISTS "${KLASS_DESKTOP_THEME_SOURCE_TOOL}")
        message(FATAL_ERROR "KLASS_DESKTOP_THEME_GENERATE=ON but ${KLASS_DESKTOP_THEME_SOURCE_TOOL} does not exist")
    endif()
    set(KLASS_DESKTOP_THEME_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/klass-theme")
    add_custom_target(klass-desktoptheme ALL
        COMMAND "${Python3_EXECUTABLE}" "${KLASS_DESKTOP_THEME_SOURCE_TOOL}"
                --source-dir "${CMAKE_CURRENT_SOURCE_DIR}"
                --install-dir "${KLASS_DESKTOP_THEME_OUTPUT_DIR}"
                --theme-name "${PROJECT_NAMESPACE}"
                --radius "${KLASS_DESKTOP_THEME_RADIUS}"
                --glass auto
                --version "${PROJECT_VERSION}"
                --quiet
        BYPRODUCTS "${KLASS_DESKTOP_THEME_OUTPUT_DIR}/metadata.json"
        COMMENT "Generating Klass Plasma style (radius ${KLASS_DESKTOP_THEME_RADIUS}px)"
        VERBATIM)
    set(KLASS_DESKTOP_THEME_INSTALL_SOURCE "${KLASS_DESKTOP_THEME_OUTPUT_DIR}")
else()
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/metadata.json.in" "${CMAKE_CURRENT_BINARY_DIR}/metadata.json" @ONLY)
    set(KLASS_DESKTOP_THEME_INSTALL_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

install(FILES "${KLASS_DESKTOP_THEME_INSTALL_SOURCE}/plasmarc"
        DESTINATION "${PACKAGE_INSTALL_DATADIR}/${PROJECT_NAMESPACE}")
if(KLASS_DESKTOP_THEME_GENERATE)
    install(FILES "${KLASS_DESKTOP_THEME_OUTPUT_DIR}/metadata.json"
            DESTINATION "${PACKAGE_INSTALL_DATADIR}/${PROJECT_NAMESPACE}")
else()
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/metadata.json"
            DESTINATION "${PACKAGE_INSTALL_DATADIR}/${PROJECT_NAMESPACE}")
endif()
install(DIRECTORY "${KLASS_DESKTOP_THEME_INSTALL_SOURCE}/dialogs/"
        DESTINATION "${PACKAGE_INSTALL_DATADIR}/${PROJECT_NAMESPACE}/dialogs")
install(DIRECTORY "${KLASS_DESKTOP_THEME_INSTALL_SOURCE}/widgets/"
        DESTINATION "${PACKAGE_INSTALL_DATADIR}/${PROJECT_NAMESPACE}/widgets")
foreach(variant opaque solid translucent)
    if(KLASS_DESKTOP_THEME_GENERATE)
        install(DIRECTORY "${KLASS_DESKTOP_THEME_OUTPUT_DIR}/${variant}/"
                DESTINATION "${PACKAGE_INSTALL_DATADIR}/${PROJECT_NAMESPACE}/${variant}")
    else()
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${variant}/"
                DESTINATION "${PACKAGE_INSTALL_DATADIR}/${PROJECT_NAMESPACE}/${variant}")
    endif()
endforeach()
