set(ISPENTIT_SQLCIPHER_SOURCE "" CACHE PATH "Directory containing pinned generated SQLCipher sqlite3.c and sqlite3.h")
foreach(item IN ITEMS sqlite3.c sqlite3.h)
  if(NOT EXISTS "${ISPENTIT_SQLCIPHER_SOURCE}/${item}")
    message(FATAL_ERROR "Generate pinned SQLCipher sources first; see doc/storage-prototype.md")
  endif()
endforeach()
file(SHA256 "${ISPENTIT_SQLCIPHER_SOURCE}/sqlite3.c" sqlcipher_c_hash)
file(SHA256 "${ISPENTIT_SQLCIPHER_SOURCE}/sqlite3.h" sqlcipher_h_hash)
if(NOT sqlcipher_c_hash STREQUAL "8640c653acadf665cce6331646f60b5b74a4690746f2c4a2d8f688a0570a0c0c" OR
   NOT sqlcipher_h_hash STREQUAL "8a9d1bff44d75174ca6dea3ea9bac50a6104d86facb566647b8bb839375b7b3a")
  message(FATAL_ERROR "SQLCipher generated sources do not match the reviewed pin")
endif()
find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
add_library(ispentit_sqlcipher STATIC "${ISPENTIT_SQLCIPHER_SOURCE}/sqlite3.c")
target_include_directories(ispentit_sqlcipher SYSTEM PUBLIC "${ISPENTIT_SQLCIPHER_SOURCE}")
target_compile_definitions(ispentit_sqlcipher PUBLIC SQLITE_HAS_CODEC PRIVATE
  SQLITE_TEMP_STORE=3 SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION
  SQLITE_EXTRA_INIT=sqlcipher_extra_init SQLITE_EXTRA_SHUTDOWN=sqlcipher_extra_shutdown)
target_link_libraries(ispentit_sqlcipher PRIVATE OpenSSL::Crypto Threads::Threads ${CMAKE_DL_LIBS})
if(MSVC)
  target_compile_options(ispentit_sqlcipher PRIVATE /W0)
endif()
if(ISPENTIT_SANITIZERS)
  target_compile_options(ispentit_sqlcipher PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(ispentit_sqlcipher PRIVATE -fsanitize=address,undefined)
endif()
add_library(ispentit_storage_prototype STATIC prototype_store.cpp)
target_include_directories(ispentit_storage_prototype PUBLIC include)
target_link_libraries(ispentit_storage_prototype PUBLIC iSpentIt::engine PRIVATE ispentit_sqlcipher)
set_target_properties(ispentit_storage_prototype PROPERTIES CXX_EXTENSIONS OFF)
ispentit_compiler_options(ispentit_storage_prototype)

if(ISPENTIT_IMPORT_WORKFLOW)
  # Share the store implementation. Only the application resolves the user's
  # lock directory, even in builds that also produce the test executables.
  add_library(ispentit_store_objects OBJECT import_store.cpp action_chain.cpp document_gateway.cpp verification_cache.cpp)
  add_library(ispentit_import_store STATIC document_lock.cpp $<TARGET_OBJECTS:ispentit_store_objects>)
  # The synthetic UI benchmark also uses this library with BUILD_TESTING off.
  add_library(ispentit_test_import_store STATIC EXCLUDE_FROM_ALL document_lock.cpp
    ../../tests/storage/test_lock_directory.cpp $<TARGET_OBJECTS:ispentit_store_objects>)
  target_compile_definitions(ispentit_test_import_store PRIVATE ISPENTIT_TEST_LOCKS)

  foreach(store IN ITEMS ispentit_store_objects ispentit_import_store ispentit_test_import_store)
    target_include_directories(${store} PUBLIC include "${PROJECT_SOURCE_DIR}/src/app/include")
    target_link_libraries(${store} PUBLIC iSpentIt::engine ispentit_diagnostics
      PRIVATE OpenSSL::Crypto ispentit_sqlcipher ispentit_import_view)
    if(WIN32)
      target_link_libraries(${store} PRIVATE shell32 ole32 uuid)
    endif()
    if(ISPENTIT_RULES)
      # The repository re-runs the one application matcher. PCRE2 stays on iSpentIt::rules.
      target_compile_definitions(${store} PRIVATE ISPENTIT_RULES_STORAGE)
      target_link_libraries(${store} PRIVATE iSpentIt::rules ispentit_rule_preview)
    endif()
    set_target_properties(${store} PROPERTIES CXX_EXTENSIONS OFF)
    ispentit_compiler_options(${store})
  endforeach()
endif()
