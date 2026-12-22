# Klass's fork of KWin's Desktop Effects settings page (KWin 6.8.4, GPL-2.0-or-later).
# The only change from upstream is that Glass and Rounded Corners are kept out of the list:
# both are bundled and toggled in Klass's Appearance tab, so they must not show up twice.
# Installed as a user plugin, it shadows the system kcm_kwin_effects.so and keeps KWin loadable.
find_package(Qt6 QUIET COMPONENTS Core Gui Qml Quick DBus)
foreach(_klass_mod KCMUtils I18n XmlGui Package ConfigWidgets CoreAddons)
    find_package(KF6${_klass_mod} QUIET)
endforeach()
find_package(KF6Config QUIET)

if(NOT Qt6Quick_FOUND OR NOT Qt6Qml_FOUND OR NOT KF6KCMUtils_FOUND OR NOT KF6I18n_FOUND OR NOT KF6XmlGui_FOUND OR NOT KF6Package_FOUND OR NOT KF6ConfigWidgets_FOUND OR NOT KF6CoreAddons_FOUND OR NOT KF6Config_FOUND OR NOT TARGET KWin::kwin)
    message(WARNING "Qt6 Quick/Qml or KF6 KCMUtils/XmlGui/Package packages not found: skipping Klass's Desktop Effects page override (Glass and Rounded Corners stay visible in Desktop Effects)")
    return()
endif()

set(CMAKE_AUTOMOC ON)
set(BUILD_SHARED_LIBS ON)
add_definitions(-DTRANSLATION_DOMAIN="kcm_kwin_effects")

get_target_property(_kwin_kwin_incs KWin::kwin INTERFACE_INCLUDE_DIRECTORIES)
set(kcm_kwin_effects_SRCS
    kcm.cpp
    kcm.h
    effectsmodel.cpp
    effectsmodel.h
    effectsfilterproxymodel.cpp
    effectsfilterproxymodel.h
    desktopeffectsdata.cpp
    desktopeffectsdata.h
)
qt_add_dbus_interface(kcm_kwin_effects_SRCS org.kde.kwin.Effects.xml kwin_effects_interface)
kcmutils_add_qml_kcm(kcm_kwin_effects SOURCES ${kcm_kwin_effects_SRCS} DISABLE_DESKTOP_FILE_GENERATION)
set_target_properties(kcm_kwin_effects PROPERTIES PREFIX "")
target_include_directories(kcm_kwin_effects PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
    ${_kwin_kwin_incs})
target_link_libraries(kcm_kwin_effects PRIVATE
    Qt6::DBus Qt6::Quick Qt6::Qml
    KF6::KCMUtils KF6::KCMUtilsQuick KF6::I18n KF6::XmlGui KF6::Package
    KF6::ConfigCore KF6::ConfigWidgets KF6::CoreAddons)
