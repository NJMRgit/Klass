install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/"
        DESTINATION "${KDE_INSTALL_DATADIR}/klass/qml"
        FILES_MATCHING
            PATTERN "*.qml"
            PATTERN "*.js"
            PATTERN "README.md")
