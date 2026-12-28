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
    file(GLOB_RECURSE KLASS_DESKTOP_THEME_INPUTS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/*.svg"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.svgz"
        "${CMAKE_CURRENT_SOURCE_DIR}/plasmarc"
        "${CMAKE_CURRENT_SOURCE_DIR}/metadata.json.in")
    set(KLASS_DESKTOP_THEME_STAMP "${KLASS_DESKTOP_THEME_OUTPUT_DIR}/.generated")
    add_custom_command(
        OUTPUT "${KLASS_DESKTOP_THEME_STAMP}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${KLASS_DESKTOP_THEME_OUTPUT_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${KLASS_DESKTOP_THEME_OUTPUT_DIR}"
        COMMAND "${Python3_EXECUTABLE}" "${KLASS_DESKTOP_THEME_SOURCE_TOOL}"
                --source-dir "${CMAKE_CURRENT_SOURCE_DIR}"
                --install-dir "${KLASS_DESKTOP_THEME_OUTPUT_DIR}"
                --theme-name "${PROJECT_NAMESPACE}"
                --radius "${KLASS_DESKTOP_THEME_RADIUS}"
                --glass auto
                --version "${PROJECT_VERSION}"
                --quiet
        COMMAND "${CMAKE_COMMAND}" -E copy
                "${CMAKE_CURRENT_SOURCE_DIR}/plasmarc"
                "${KLASS_DESKTOP_THEME_OUTPUT_DIR}/plasmarc"
        COMMAND "${CMAKE_COMMAND}" -E touch "${KLASS_DESKTOP_THEME_STAMP}"
        DEPENDS "${KLASS_DESKTOP_THEME_SOURCE_TOOL}" ${KLASS_DESKTOP_THEME_INPUTS}
        BYPRODUCTS
            "${KLASS_DESKTOP_THEME_OUTPUT_DIR}/metadata.json"
            "${KLASS_DESKTOP_THEME_OUTPUT_DIR}/plasmarc"
        COMMENT "Generating Klass Plasma style (radius ${KLASS_DESKTOP_THEME_RADIUS}px)"
        VERBATIM)
    add_custom_target(klass-desktoptheme ALL DEPENDS "${KLASS_DESKTOP_THEME_STAMP}")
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
