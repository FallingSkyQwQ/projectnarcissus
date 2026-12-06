# SPDX-License-Identifier: GPL-3.0-only
# Protocol-only: no UI, listener, persistent store or production HTTP adapter.
add_library(narcissus_accounts STATIC
  account_types.cc account_types.h security.cc security.h
  protocol_validation.cc protocol_validation.h transport.cc transport.h
  oauth.cc oauth.h microsoft.cc microsoft.h authlib.cc authlib.h
  credential_store.h)
target_include_directories(narcissus_accounts PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(narcissus_accounts PUBLIC narcissus_qt Qt6::Core Qt6::Network
  PRIVATE narcissus_warnings)
