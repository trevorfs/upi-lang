cmake_minimum_required(VERSION 3.16)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" UPI_VERSION LIMIT_COUNT 1)
project(upi VERSION ${UPI_VERSION} LANGUAGES C)

# Embed Upi in a CMake project, either installed or as a subdirectory:
#   add_subdirectory(upi-lang)
#   target_link_libraries(my_app PRIVATE upi::upi)
# HTTPS is on when OpenSSL is found; force off with -DUPI_TLS=OFF.
option(UPI_TLS "Build with HTTPS support (OpenSSL)" ON)
option(UPI_BUILD_CLI "Build the upi command-line binary" ON)

add_library(upi STATIC native/upi.c)
add_library(upi::upi ALIAS upi)
target_compile_definitions(upi PRIVATE UPI_NO_MAIN)
target_include_directories(upi PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
target_link_libraries(upi PUBLIC m)
find_package(Threads REQUIRED)
target_link_libraries(upi PUBLIC Threads::Threads)

if(UPI_TLS)
  find_package(OpenSSL)
  if(OpenSSL_FOUND)
    target_compile_definitions(upi PRIVATE UPI_WITH_TLS)
    target_link_libraries(upi PUBLIC OpenSSL::SSL OpenSSL::Crypto)
  else()
    message(WARNING "OpenSSL not found: building http-only (https:// will error clearly)")
  endif()
endif()

if(UPI_BUILD_CLI)
  add_executable(upi-cli native/upi.c)
  set_target_properties(upi-cli PROPERTIES OUTPUT_NAME upi)
  target_link_libraries(upi-cli PRIVATE m Threads::Threads)
  if(UPI_TLS AND OpenSSL_FOUND)
    target_compile_definitions(upi-cli PRIVATE UPI_WITH_TLS)
    target_link_libraries(upi-cli PRIVATE OpenSSL::SSL OpenSSL::Crypto)
  endif()
  install(TARGETS upi-cli RUNTIME DESTINATION bin)
endif()

include(GNUInstallDirs)
install(TARGETS upi ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES include/upi.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY stdlib/ DESTINATION ${CMAKE_INSTALL_DATADIR}/upi/stdlib)
install(FILES README.md CHANGELOG.md LICENSE VERSION
        DESTINATION ${CMAKE_INSTALL_DATADIR}/upi)
