# Local packaging only; the regular ./build/iSpentIt executable stays available.
if(APPLE)
  # Qt Quick deployment includes SVG plugins. Make their split-install framework
  # discoverable from the bundle itself before macdeployqt scans dependencies.
  find_package(Qt6 6.8 REQUIRED COMPONENTS Svg)
  qt_add_executable(ispentit_macos_bundle MACOSX_BUNDLE EXCLUDE_FROM_ALL import_main.cpp)
  target_link_libraries(ispentit_macos_bundle PRIVATE ispentit_import_model ispentit_import_store ispentit_help Qt6::Quick Qt6::QuickControls2 Qt6::Svg)
  qt_add_resources(ispentit_macos_bundle "bundle_ui" PREFIX "/ispentit" FILES ImportMain.qml about/AboutWindow.qml ClearableSearchField.qml NavigableTextField.qml CategoryCompletion.qml Theme.qml CalendarPicker.qml ReportsWorkspace.qml ReportChart.qml ReportPdfDialog.qml help/HelpWindow.qml)
  qt_add_resources(ispentit_macos_bundle "bundle_help" PREFIX "/ispentit/help" BASE "${ISPENTIT_HELP_BUNDLE}" FILES ${ISPENTIT_HELP_BUNDLE_FILES})
  qt_add_resources(ispentit_macos_bundle "bundle_icons" PREFIX "/ispentit/images"
    BASE "${PROJECT_SOURCE_DIR}/assets/images" FILES ${ispentit_icon_files})
  set(icon "${PROJECT_SOURCE_DIR}/assets/images/iSpentIt_light.icns")
  target_sources(ispentit_macos_bundle PRIVATE "${icon}")
  set_source_files_properties("${icon}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_target_properties(ispentit_macos_bundle PROPERTIES
    OUTPUT_NAME iSpentIt
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/local-app"
    MACOSX_BUNDLE_BUNDLE_NAME iSpentIt
    MACOSX_BUNDLE_COPYRIGHT "© 2026 Stefan Wessels"
    MACOSX_BUNDLE_GUI_IDENTIFIER "local.ispentit.desktop"
    MACOSX_BUNDLE_ICON_FILE iSpentIt_light.icns
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/packaging/macos/Info.plist.in")
  ispentit_compiler_options(ispentit_macos_bundle)
elseif(WIN32)
  enable_language(RC)
  configure_file("${PROJECT_SOURCE_DIR}/packaging/iSpentIt.rc.in" "${CMAKE_CURRENT_BINARY_DIR}/iSpentIt.rc" @ONLY)
  # Merge DPI awareness with the linker's execution-level manifest for both Windows channels.
  target_sources(ispentit_import_experiment PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/iSpentIt.rc"
    "${PROJECT_SOURCE_DIR}/packaging/windows/iSpentIt.manifest")
  set_target_properties(ispentit_import_experiment PROPERTIES WIN32_EXECUTABLE TRUE)
else()
  include(GNUInstallDirs)
  install(TARGETS ispentit_import_experiment RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT iSpentIt)
  install(FILES "${PROJECT_SOURCE_DIR}/packaging/iSpentIt.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications" COMPONENT iSpentIt)
  foreach(size 16 32 64 128 256 512 1024)
    install(FILES "${PROJECT_SOURCE_DIR}/assets/images/iSpentIt_light_${size}.png"
      DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps"
      RENAME iSpentIt.png COMPONENT iSpentIt)
  endforeach()
endif()
