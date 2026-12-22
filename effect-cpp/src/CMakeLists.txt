kcoreaddons_add_plugin(klass_decorations
    SOURCES DecorationsEffect.h DecorationsEffect.cpp plugin.cpp
    INSTALL_NAMESPACE "kwin/effects/plugins")

target_link_libraries(klass_decorations PRIVATE
    KWin::kwin
    KF6::ConfigCore
    KF6::ConfigGui
    KF6::CoreAddons
    Qt6::Gui
    Qt6::DBus
    epoxy::epoxy
    xcb xcb-shape)

target_include_directories(klass_decorations PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
