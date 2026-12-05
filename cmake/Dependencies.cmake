include(FetchContent)
# Local archives are optional; every source, cached or remote, is hash checked.
function(narcissus_source name version url hash)
  set(source_url "${url}")
  set(local "${PROJECT_SOURCE_DIR}/.local/dependency-sources/${name}-${version}.tar.gz")
  if(EXISTS "${local}")
    set(source_url "${local}")
  endif()
  FetchContent_Declare(${name} URL "${source_url}"
    URL_HASH "SHA256=${hash}" DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    OVERRIDE_FIND_PACKAGE)
endfunction()
narcissus_source(zlib 1.4
  https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.gz
  02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584)
set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(zlib)
# libarchive replaces CMAKE_MODULE_PATH; redirect find_package to the exact
# already-built static zlib instead of relying on a custom Find module.
file(WRITE "${CMAKE_FIND_PACKAGE_REDIRECTS_DIR}/zlib-extra.cmake"
  "set(ZLIB_FOUND TRUE)\nset(ZLIB_INCLUDE_DIR \"${zlib_SOURCE_DIR};${zlib_BINARY_DIR}\")\nset(ZLIB_LIBRARIES zlibstatic)\n")
set(ZLIB_WINAPI FALSE CACHE BOOL "Pinned zlib uses the standard ABI" FORCE)
set(ZLIB_DLL FALSE CACHE BOOL "Pinned zlib is static" FORCE)
set(WITHOUT_ZLIB_DLL TRUE CACHE BOOL "Pinned zlib is static" FORCE)
narcissus_source(libarchive 3.8.11
  https://github.com/libarchive/libarchive/releases/download/v3.8.11/libarchive-3.8.11.tar.gz
  900fe9fc7237c2b04f090f3c3648de8fe597525771f5035016537ce2d667d12b)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
foreach(feature WERROR MBEDTLS NETTLE OPENSSL MD LIBB2 LZ4 LZO LZMA ZSTD BZip2
    LIBXML2 BSDXML EXPAT WIN32_XMLLITE PCREPOSIX PCRE2POSIX CNG TAR CPIO CAT UNZIP
    XATTR ACL ICONV TEST COVERAGE INSTALL CLANG_TIDY)
  set(ENABLE_${feature} OFF CACHE BOOL "" FORCE)
endforeach()
set(ENABLE_ZLIB ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(libarchive)
target_compile_definitions(archive_static INTERFACE LIBARCHIVE_STATIC)
