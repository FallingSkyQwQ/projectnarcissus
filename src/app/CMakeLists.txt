add_library(narcissus_typography STATIC
  typography/brand_typography.cc typography/brand_typography.h)
target_include_directories(narcissus_typography PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(narcissus_typography PUBLIC Qt6::Gui PRIVATE narcissus_warnings)
qt_extract_metatypes(narcissus_typography)

add_library(narcissus_window STATIC
  window/window_controller.cc window/window_controller.h)
target_include_directories(narcissus_window PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(narcissus_window PUBLIC Qt6::Gui Qt6::Quick
  PRIVATE narcissus_warnings)
if(WIN32)
  target_link_libraries(narcissus_window PRIVATE dwmapi user32)
endif()
qt_extract_metatypes(narcissus_window)

qt_add_executable(narcissus main.cc qml_types.h translation_manager.cc
  translation_manager.h)
set(qml_files
  qml/Main.qml
  qml/style/Theme.qml
  qml/components/ActionButton.qml
  qml/components/PageHeading.qml
  qml/components/CreateVersionDialog.qml
  qml/components/TitleBar.qml
  qml/components/WindowControlButton.qml
  qml/pages/HomePage.qml
  qml/pages/LibraryPage.qml
  qml/pages/TaskPage.qml
  qml/components/SettingsForm.qml
  qml/pages/SettingsPage.qml
  qml/pages/FirstRunPage.qml)
# Keep the existing module resource URLs while organizing source files.
foreach(qml_file IN LISTS qml_files)
  get_filename_component(qml_name "${qml_file}" NAME)
  set_source_files_properties("${qml_file}" PROPERTIES
    QT_RESOURCE_ALIAS "qml/${qml_name}")
endforeach()
set_source_files_properties(qml/style/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(narcissus
  URI Narcissus VERSION 1.0
  QML_FILES ${qml_files})
target_link_libraries(narcissus PRIVATE narcissus_qt narcissus_window narcissus_typography narcissus_warnings
  Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::QuickDialogs2 Qt6::Svg)
add_dependencies(narcissus narcissus_game_host)
set_target_properties(narcissus PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Reuse Qt's response file verbatim so imports and generated resources cannot
# drift from the standard lint target. Its dependency prepares QML type metadata.
set(qml_lint_response "${CMAKE_CURRENT_BINARY_DIR}/.rcc/qmllint/narcissus.rsp")
add_custom_target(narcissus_qmllint_strict
  COMMAND Qt6::qmllint --max-warnings 0 "@${qml_lint_response}"
  DEPENDS narcissus_qmllint
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  VERBATIM)
set(NARCISSUS_QMLLINT_RESPONSE "${qml_lint_response}" PARENT_SCOPE)


qt_add_translations(narcissus
  TS_FILES ../../translations/narcissus_en.ts ../../translations/narcissus_zh_CN.ts
  QM_FILES_OUTPUT_VARIABLE qm_files)
qt_add_resources(narcissus catalogs PREFIX "/i18n"
  BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES ${qm_files})
set(NARCISSUS_QM_FILES ${qm_files} PARENT_SCOPE)
file(GLOB icon_files CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/assets/icons/*.svg")
qt_add_resources(narcissus icons PREFIX "/icons"
  BASE "${PROJECT_SOURCE_DIR}/assets/icons" FILES ${icon_files})

set(font_files
  "${PROJECT_SOURCE_DIR}/assets/fonts/NotoSerif.ttf"
  "${PROJECT_SOURCE_DIR}/assets/fonts/OFL.txt")
qt_add_resources(narcissus brand_fonts PREFIX "/fonts"
  BASE "${PROJECT_SOURCE_DIR}/assets/fonts" FILES ${font_files})
set(NARCISSUS_APP_FONT_FILES ${font_files} PARENT_SCOPE)

install(TARGETS narcissus RUNTIME DESTINATION bin)
install(FILES "${PROJECT_SOURCE_DIR}/assets/fonts/OFL.txt" DESTINATION assets/fonts)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"
  "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES" DESTINATION .)
qt_generate_deploy_qml_app_script(TARGET narcissus OUTPUT_SCRIPT deploy_script
  NO_UNSUPPORTED_PLATFORM_ERROR)
install(SCRIPT ${deploy_script})

# GUI regression tests compile the same QML and foreign declarations, not mocks.
list(TRANSFORM qml_files PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
set(NARCISSUS_APP_QML_FILES ${qml_files} PARENT_SCOPE)
set(NARCISSUS_APP_ICON_FILES ${icon_files} PARENT_SCOPE)
