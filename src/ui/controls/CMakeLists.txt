qt_add_qml_module(ispentit_controls_style
    URI iSpentItControls
    VERSION 1.0
    RESOURCE_PREFIX "/qt/qml"
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/iSpentItControls"
    QML_FILES
        Button.qml
        ScrollBar.qml
        ToolButton.qml)
