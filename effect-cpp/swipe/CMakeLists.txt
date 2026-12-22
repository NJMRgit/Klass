kcoreaddons_add_plugin(klass_swipe
    SOURCES SwipeEffect.h SwipeEffect.cpp main.cpp
    INSTALL_NAMESPACE "kwin/effects/plugins")

target_link_libraries(klass_swipe PRIVATE
    KWin::kwin
    ${KLASS_MODIFIER_ONLY_LIBS}
    KF6::ConfigCore
    KF6::CoreAddons
    Qt6::Gui
    Qt6::DBus)
