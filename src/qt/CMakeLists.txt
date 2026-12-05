add_library(narcissus_qt STATIC
  atomic_publish.cc atomic_publish.h
  http_client.cc http_client.h
  download_service.cc download_service.h
  safe_archive.cc safe_archive.h
  java_runtime.cc java_runtime.h
  shutdown_guard.cc shutdown_guard.h
  error.cc error.h error_presentation.cc
  profile_paths.cc profile_paths.h
  repository.cc repository.h
  local_logger.cc local_logger.h
  task_coordinator.cc task_coordinator.h
  settings_store.cc settings_store.h
  settings_controller.cc settings_controller.h
  instance_model.cc instance_model.h
  task_model.cc task_model.h
  application_facade.cc application_facade.h)
target_include_directories(narcissus_qt PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(narcissus_qt PUBLIC narcissus_domain Qt6::Core Qt6::Sql Qt6::Concurrent Qt6::Network archive_static
  PRIVATE narcissus_warnings zlibstatic)

qt_extract_metatypes(narcissus_qt)
