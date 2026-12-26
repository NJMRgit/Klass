# Glass: Klass's folded-in fork of the kwin-effects-glass blur effect (plugin id stays
# "glassfix", config group stays [Effect-blurplus]). The sources match upstream Glass 1.6.3
# with the surface-region fix from commit 9545af6; only the build glue lives here.
find_package(Qt6 REQUIRED COMPONENTS Gui Core DBus Widgets OpenGL Network Xml)
find_package(KF6 REQUIRED COMPONENTS Config I18n GuiAddons KCMUtils)
find_package(KDecoration3 REQUIRED)
find_package(KWinDBusInterface CONFIG REQUIRED)

set(GLASS_KWIN_67 OFF)
set(GLASS_KWIN_68 OFF)
if(KWin_VERSION VERSION_GREATER_EQUAL 6.7)
    set(GLASS_KWIN_67 ON)
endif()
if(KWin_VERSION VERSION_GREATER_EQUAL 6.8)
    set(GLASS_KWIN_68 ON)
endif()

add_definitions(-DTRANSLATION_DOMAIN="kwin_effects_glass")
add_compile_definitions(ABOUT_VERSION_STRING="1.6.3")

# Read compat preambles and helper shaders (same expansion as the standalone project).
file(READ shaders/compat_core.glsl COMPAT_CORE)
file(READ shaders/oklab.glsl OKLAB_SHADER)
file(READ shaders/snells-glass.glsl SNELLS_GLASS_SHADER)
file(READ shaders/rim.glsl RIM_SHADER)
file(READ shaders/glass.glsl GLASS_SHADER)

string(REPLACE "#include \"snells-glass.glsl\"" "${SNELLS_GLASS_SHADER}" GLASS_SHADER "${GLASS_SHADER}")
string(REPLACE "#include \"rim.glsl\"" "${RIM_SHADER}" GLASS_SHADER "${GLASS_SHADER}")

# Generated shaders go to the build tree, not the source tree.
set(GLASS_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GLASS_GENERATED_DIR}")

function(generate_shader_variants input_glsl output_base)
    file(READ "${input_glsl}" SHADER_SRC)
    string(REPLACE "#include \"oklab.glsl\"" "${OKLAB_SHADER}" SHADER_SRC_EXPANDED "${SHADER_SRC}")
    string(REPLACE "#include \"glass.glsl\"" "${GLASS_SHADER}" SHADER_SRC_EXPANDED "${SHADER_SRC_EXPANDED}")
    file(WRITE "${GLASS_GENERATED_DIR}/${output_base}${ARGN}" "${COMPAT_CORE}\n${SHADER_SRC_EXPANDED}")
endfunction()

generate_shader_variants(shaders/vertex.glsl vertex .vert)
generate_shader_variants(shaders/onscreen_rounded_vertex.glsl onscreen_rounded .vert)
generate_shader_variants(shaders/downsample.glsl downsample .frag)
generate_shader_variants(shaders/upsample.glsl upsample .frag)
generate_shader_variants(shaders/noise.glsl noise .frag)
generate_shader_variants(shaders/onscreen_rounded.glsl onscreen_rounded .frag)

set(GLASS_SHADER_FILES
    "${GLASS_GENERATED_DIR}/downsample.frag"
    "${GLASS_GENERATED_DIR}/noise.frag"
    "${GLASS_GENERATED_DIR}/onscreen_rounded.frag"
    "${GLASS_GENERATED_DIR}/onscreen_rounded.vert"
    "${GLASS_GENERATED_DIR}/upsample.frag"
    "${GLASS_GENERATED_DIR}/vertex.vert"
)

set(glass_SOURCES
    blur.cpp
    settings.cpp
    main.cpp
    blur.h
    settings.h
)

kconfig_add_kcfg_files(glass_SOURCES
    blurconfig.kcfgc
)

add_library(glassfix MODULE ${glass_SOURCES})
# same shader-file resources as upstream blur.qrc, without writing to the source tree
qt_add_resources(glassfix "blur"
    PREFIX "/effects/glassfix/generated"
    BASE "${GLASS_GENERATED_DIR}"
    FILES ${GLASS_SHADER_FILES}
)
target_include_directories(glassfix PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(glassfix PRIVATE
    KDecoration3::KDecoration
    KF6::ConfigGui
    KWin::kwin
    Qt6::Gui
    Qt6::Core
    Qt6::DBus
    Qt6::Widgets
    Qt6::OpenGL
    Qt6::Network
    Qt6::Xml
)
if(GLASS_KWIN_67)
    target_compile_definitions(glassfix PRIVATE GLASS_KWIN_67)
endif()
if(GLASS_KWIN_68)
    target_compile_definitions(glassfix PRIVATE GLASS_KWIN_68)
endif()
install(TARGETS glassfix DESTINATION "${KDE_INSTALL_QTPLUGINDIR}/kwin/effects/plugins")

# The settings of this effect are embedded in Klass's Appearance tab (effect-cpp/config/EffectPanels.cpp);
# no separate KDE settings page is installed, so the effect is controlled from Klass only.
