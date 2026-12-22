# Klass decorations: a KWin effect that rounds window corners and paints Klass's focus ring and borders
# as part of painting the window, so they follow window animations exactly.
cmake_minimum_required(VERSION 3.20)
project(klass_effects VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
# the plugin factories hide K_PLUGIN_FACTORY behind KWin's macros: tell AutoMoc about them, like KWin's own effects do
list(APPEND CMAKE_AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY KWIN_EFFECT_FACTORY_SUPPORTED KWIN_EFFECT_FACTORY_ENABLED KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "/usr" CACHE PATH "Install prefix" FORCE)
endif()

# install where Qt looks for plugins on this system (ECM guesses lib/plugins on Arch)
if(NOT KDE_INSTALL_QTPLUGINDIR)
    find_program(KLASS_QMAKE NAMES qmake6 qmake-qt6 qmake)
    if(KLASS_QMAKE)
        execute_process(COMMAND ${KLASS_QMAKE} -query QT_INSTALL_PLUGINS OUTPUT_VARIABLE _qtplugins OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(_qtplugins)
            set(KDE_INSTALL_QTPLUGINDIR "${_qtplugins}" CACHE PATH "Qt plugins" FORCE)
        endif()
    endif()
endif()

# Qt's version-less CMake functions need this; some systems leave it unset when KF6 pulls in Qt6Qml
set(QT_MAJOR_VERSION 6)
set(QT_DEFAULT_MAJOR_VERSION 6)

find_package(ECM REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} ${ECM_MODULE_PATH} ${ECM_KDE_MODULE_DIR})
include(FeatureSummary)
include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets DBus)
find_package(KF6 REQUIRED COMPONENTS Config CoreAddons)
find_package(KWin REQUIRED COMPONENTS kwineffects)
find_package(epoxy REQUIRED)

if(KWin_VERSION VERSION_LESS 6.6.0)
    message(FATAL_ERROR "Klass effects need KWin 6.6 or newer, found ${KWin_VERSION}")
endif()
# 6.7 has the void paint hooks and QRectF geometry; 6.7.90 (the 6.8 beta) has the bool ones and RectF
# 6.6 (Kubuntu 26.04 LTS) also passes the present time to prePaintScreen/prePaintWindow and has no per-screen desktops
if(KWin_VERSION VERSION_LESS 6.7.0)
    add_compile_definitions(KLASS_KWIN_66)
endif()
if(KWin_VERSION VERSION_LESS 6.7.90)
    add_compile_definitions(KLASS_KWIN_OLD)
endif()
# common/KwinVersion.h: the plugins refuse to load into another KWin than this one
add_compile_definitions(KLASS_KWIN_BUILT="${KWin_VERSION}")
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/common)
# common/ModifierOnly.h: KWin 6.8 holds KGlobalAccelD itself; the effects call it through the copy KWin has loaded (dlsym), so
# nothing is linked and no header package is needed
set(KLASS_MODIFIER_ONLY_LIBS ${CMAKE_DL_LIBS})

add_subdirectory(src)
add_subdirectory(switch)
add_subdirectory(motion)
add_subdirectory(swipe)
add_subdirectory(mirror)
add_subdirectory(overview)
# Glass (blur, plugin id glassfix) and Rounded Corners (ShapeCorners, plugin id kwin4_effect_shapecorners)
# are built and installed by Klass; their kwinrc groups stay [Effect-blurplus] and [Round-Corners].
add_subdirectory(glass)
add_subdirectory(rounded)
add_subdirectory(config)
# keeps Glass and Rounded Corners out of KDE's Desktop Effects page; Klass toggles them in Appearance
add_subdirectory(kcm_kwin_effects)
add_subdirectory(shaders)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
