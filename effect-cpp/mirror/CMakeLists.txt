kcoreaddons_add_plugin(klass_mirror
    SOURCES MirrorEffect.h MirrorEffect.cpp main.cpp
    INSTALL_NAMESPACE "kwin/effects/plugins")

target_link_libraries(klass_mirror PRIVATE
    KWin::kwin
    KF6::ConfigCore
    KF6::CoreAddons
    Qt6::Gui
    epoxy::epoxy)

target_include_directories(klass_mirror PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
