add_library(narcissus_qt STATIC
  settings_store.cc settings_store.h
  settings_controller.cc settings_controller.h
  instance_model.cc instance_model.h
  task_model.cc task_model.h
  application_facade.cc application_facade.h)
target_include_directories(narcissus_qt PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(narcissus_qt PUBLIC narcissus_domain Qt6::Core
  PRIVATE narcissus_warnings)

qt_extract_metatypes(narcissus_qt)
