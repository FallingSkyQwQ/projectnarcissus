add_library(narcissus_domain STATIC settings.cc)
target_include_directories(narcissus_domain PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(narcissus_domain PRIVATE narcissus_warnings)
