# SPDX-License-Identifier: GPL-3.0-only
# Account protocol and bounded network services. No UI or persistent store.
add_library(narcissus_accounts STATIC
  account_types.cc account_types.h security.cc security.h
  protocol_validation.cc protocol_validation.h transport.cc transport.h
  oauth.cc oauth.h microsoft.cc microsoft.h authlib.cc authlib.h
  credential_store.h
  network/secure_transport.cc network/secure_transport.h
  network/network_io_internal.cc network/network_io_internal.h
  network/http_response_internal.cc network/http_response_internal.h
  network/address_policy_internal.cc network/address_policy_internal.h
  callback/oauth_loopback_listener.cc callback/oauth_loopback_listener.h
  callback/exclusive_loopback_internal.cc callback/exclusive_loopback_internal.h)
target_include_directories(narcissus_accounts PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(narcissus_accounts PUBLIC narcissus_qt Qt6::Core Qt6::Network
  PRIVATE narcissus_warnings)

if(WIN32)
  target_link_libraries(narcissus_accounts PRIVATE ws2_32)
endif()
