find_package(Qt6 REQUIRED COMPONENTS Quick Qml)

kcoreaddons_add_plugin(klass_overview
    SOURCES OverviewEffect.h OverviewEffect.cpp main.cpp
    INSTALL_NAMESPACE "kwin/effects/plugins")

qt_add_resources(klass_overview klass_overview_qml
    PREFIX "/klass/overview"
    FILES qml/Main.qml qml/SearchResults.qml qml/tile.frag.qsb qml/kawase_down.frag.qsb qml/kawase_up.frag.qsb qml/dst.frag.qsb qml/pad.frag.qsb qml/shadow.frag.qsb qml/desk.frag.qsb)

target_include_directories(klass_overview PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_link_libraries(klass_overview PRIVATE
    KWin::kwin
    ${KLASS_MODIFIER_ONLY_LIBS}
    KF6::ConfigCore
    KF6::ConfigGui
    KF6::CoreAddons
    Qt6::Gui
    Qt6::DBus
    Qt6::Quick
    Qt6::Qml)
