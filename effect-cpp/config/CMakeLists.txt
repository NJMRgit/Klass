# Klass's settings page for System Settings (Window Management > KWin Scripts > Klass > Configure).
# It shows the same config.ui and main.xml as KWin's generic script page, plus reset buttons.
find_package(Qt6 QUIET COMPONENTS UiTools DBus Network)
# one find_package per module: a missing component of the already required KF6 package would
# make feature_summary() in the parent abort the whole build
foreach(_klass_mod KCMUtils ConfigWidgets WidgetsAddons GlobalAccel XmlGui I18n)
    find_package(KF6${_klass_mod} QUIET)
endforeach()

if(NOT Qt6UiTools_FOUND OR NOT Qt6DBus_FOUND OR NOT Qt6Network_FOUND OR NOT KF6KCMUtils_FOUND OR NOT KF6ConfigWidgets_FOUND OR NOT KF6WidgetsAddons_FOUND OR NOT KF6GlobalAccel_FOUND OR NOT KF6XmlGui_FOUND OR NOT KF6I18n_FOUND)
    message(WARNING "Qt6 UiTools or KF6 KCMUtils, ConfigWidgets, GlobalAccel, XmlGui or I18n (kf6-kglobalaccel-devel, kf6-kxmlgui-devel, kf6-ki18n-devel) not found: skipping Klass's settings page (KWin's generic one is used)")
    return()
endif()

set(CMAKE_AUTOMOC ON)
# the texts are looked up in the catalog "klass" (po/, installed by install.sh)
add_definitions(-DTRANSLATION_DOMAIN="klass")
set(kcm_klass_SRCS KlassConfig.cpp ThemePanel.cpp EffectPanels.cpp EffectPanels.h ThemeStorage.cpp ThemeStorage.h SettingsSearch.cpp SettingsSearch.h)
kconfig_add_kcfg_files(kcm_klass_SRCS KlassGlassConfig.kcfgc KlassRoundedConfig.kcfgc)
ki18n_wrap_ui(kcm_klass_SRCS ../glass/kcm/blur_config.ui ../rounded/kcm/KCM.ui)
add_library(kcm_klass MODULE ${kcm_klass_SRCS})
set_source_files_properties("../glass/kcm/blur_config.qrc" PROPERTIES AUTORCC ON)
target_sources(kcm_klass PRIVATE ../glass/kcm/blur_config.qrc)
target_include_directories(kcm_klass PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../common
    ${CMAKE_CURRENT_SOURCE_DIR}/../glass/kcm
    ${CMAKE_CURRENT_SOURCE_DIR}/../rounded/kcm)
target_link_libraries(kcm_klass PRIVATE
    KF6::KCMUtils
    KF6::ConfigCore
    KF6::ConfigGui
    KF6::ConfigWidgets
    KF6::WidgetsAddons
    KF6::GlobalAccel
    KF6::CoreAddons
    KF6::XmlGui
    KF6::I18n
    Qt6::Widgets
    Qt6::UiTools
    Qt6::DBus
    Qt6::Network)
set_target_properties(kcm_klass PROPERTIES PREFIX "")
install(TARGETS kcm_klass DESTINATION ${KDE_INSTALL_QTPLUGINDIR}/kwin/effects/configs)
