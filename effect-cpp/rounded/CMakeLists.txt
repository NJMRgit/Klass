# Rounded Corners: Klass's folded-in copy of KDE Rounded Corners (ShapeCorners) v0.11.0.r16.
# The plugin id stays "kwin4_effect_shapecorners" and the config group stays [Round-Corners].
set(QT_MAJOR_VERSION 6)

find_package(KF6 REQUIRED COMPONENTS ConfigWidgets I18n KCMUtils)
find_package(Qt6 REQUIRED COMPONENTS DBus)
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.10)
    find_package(Qt6 REQUIRED COMPONENTS CorePrivate)
endif()
find_package(epoxy REQUIRED)
find_package(XCB REQUIRED COMPONENTS XCB)
find_package(KWinDBusInterface CONFIG REQUIRED)

set(KWIN_NAMESPACE_PREFIX "kwin")
set(KWIN_VERSION "${KWin_VERSION}")

set(effect_SRCS
    Effect.h
    Effect.cpp
    Shader.h
    Shader.cpp
    Window.h
    Window.cpp
    TileChecker.h
    TileChecker.cpp
    FloatColor.h
    WindowConfig.h
    WindowConfig.cpp
    WindowManager.h
    WindowManager.cpp
    Animation.h
    Animation.cpp
    Utils.h
    plugin.cpp
)

kconfig_add_kcfg_files(effect_SRCS Config.kcfgc)
kcoreaddons_add_plugin(kwin4_effect_shapecorners SOURCES ${effect_SRCS} INSTALL_NAMESPACE "kwin/effects/plugins")

target_link_libraries(kwin4_effect_shapecorners
    Qt6::DBus
    KF6::ConfigGui
    KWin::kwin
    Qt6::CorePrivate
)

string(REPLACE "." ";" _kwin_ver_list "${KWIN_VERSION}")
list(GET _kwin_ver_list 0 _kwin_ver_major)
list(GET _kwin_ver_list 1 _kwin_ver_minor)
list(GET _kwin_ver_list 2 _kwin_ver_patch)
math(EXPR _kwin_ver_num "(${_kwin_ver_major} << 16) | (${_kwin_ver_minor} << 8) | ${_kwin_ver_patch}")
target_compile_definitions(kwin4_effect_shapecorners PRIVATE KWIN_PLUGIN_VERSION_NUM=${_kwin_ver_num})

# The settings of this effect are embedded in Klass's Appearance tab (effect-cpp/config/EffectPanels.cpp);
# no separate KDE settings page is installed, so the effect is controlled from Klass only.
add_subdirectory(shaders)
