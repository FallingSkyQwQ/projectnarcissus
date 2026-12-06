add_library(narcissus_qt STATIC
  application/application_facade.cc application/application_facade.h
  settings/settings_controller.cc settings/settings_controller.h
  settings/settings_store.cc settings/settings_store.h
  storage/repository.cc storage/repository.h
  storage/profile_paths.cc storage/profile_paths.h
  storage/atomic_publish.cc storage/atomic_publish.h
  tasks/task_coordinator.cc tasks/task_coordinator.h
  tasks/task_model.cc tasks/task_model.h
  instances/instance_model.cc instances/instance_model.h
  network/http_client.cc network/http_client.h
  network/download_service.cc network/download_service.h
  archive/safe_archive.cc archive/safe_archive.h
  java/java_runtime.cc java/java_runtime.h
  versions/version_types.h
  versions/metadata_validation.cc versions/metadata_validation.h
  versions/metadata_rules.cc versions/metadata_rules.h
  versions/metadata_parser.cc versions/metadata_parser.h
  versions/artifact_planner.cc versions/artifact_planner.h
  versions/launch_arguments.cc versions/launch_arguments.h
  minecraft/minecraft_install.cc minecraft/minecraft_install.h
  minecraft/minecraft_service.cc minecraft/minecraft_service.h
  minecraft/game_process_service.cc minecraft/game_process_service.h
  diagnostics/error.cc diagnostics/error.h
  diagnostics/error_presentation.cc
  diagnostics/local_logger.cc diagnostics/local_logger.h
  platform/shutdown_guard.cc platform/shutdown_guard.h
  platform/helper_console.h platform/desktop_test_policy.h)
target_include_directories(narcissus_qt PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(narcissus_qt PUBLIC narcissus_domain Qt6::Core Qt6::Sql Qt6::Concurrent Qt6::Network archive_static
  PRIVATE narcissus_warnings zlibstatic)

qt_extract_metatypes(narcissus_qt)

add_executable(narcissus_game_host minecraft/game_process_host.cc)
target_link_libraries(narcissus_game_host PRIVATE narcissus_qt narcissus_warnings)
set_target_properties(narcissus_game_host PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
install(TARGETS narcissus_game_host RUNTIME DESTINATION bin)

add_subdirectory(accounts)
