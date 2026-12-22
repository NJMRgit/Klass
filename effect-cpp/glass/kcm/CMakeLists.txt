set(kwin_glassfix_config_SRCS
    blur_config.cpp
    blur_config.h
    blur_config.qrc
)

ki18n_wrap_ui(kwin_glassfix_config_SRCS blur_config.ui)
kconfig_add_kcfg_files(kwin_glassfix_config_SRCS ../blurconfig.kcfgc)

# This will only work as long as KWin and KWin X11 have the same interface
qt_add_dbus_interface(kwin_glassfix_config_SRCS ${KWIN_EFFECTS_INTERFACE} kwineffects_interface)

add_library(kwin_glassfix_config MODULE ${kwin_glassfix_config_SRCS})
target_link_libraries(kwin_glassfix_config
    KF6::KCMUtils
    KF6::CoreAddons
    KF6::I18n
    Qt6::DBus
)

install(TARGETS kwin_glassfix_config DESTINATION "${KDE_INSTALL_QTPLUGINDIR}/kwin/effects/configs")
