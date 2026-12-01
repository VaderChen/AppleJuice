include(FetchContent)
FetchContent_Declare(x64arm_sqlite_source
  URL "${PROJECT_SOURCE_DIR}/third_party/sqlite-amalgamation-3540100.zip"
  URL_HASH SHA256=0a9c8e34352dad46006aa82836d5383bff9dc6bc9ce5a60553c05aa30e6ad1f9
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR x64arm-do-not-add)
FetchContent_MakeAvailable(x64arm_sqlite_source)
set(sqlite_source "${x64arm_sqlite_source_SOURCE_DIR}")
if(NOT EXISTS "${sqlite_source}/sqlite3.c")
  set(sqlite_source "${sqlite_source}/sqlite-amalgamation-3540100")
endif()

# 自訂 VFS 保留上游 pthread 互斥鎖。OS_OTHER 的預設鎖為空操作。
file(READ "${sqlite_source}/sqlite3.c" sqlite_amalgamation)
set(sqlite_mutex_probe "#  if SQLITE_OS_UNIX || defined(__CYGWIN__)")
string(FIND "${sqlite_amalgamation}" "${sqlite_mutex_probe}" sqlite_mutex_at)
if(sqlite_mutex_at EQUAL -1)
  message(FATAL_ERROR "SQLite 的 pthread 選擇條件已變更")
endif()
string(REPLACE "${sqlite_mutex_probe}" "#  if SQLITE_OS_UNIX || defined(__CYGWIN__) || SQLITE_OS_OTHER"
  sqlite_amalgamation "${sqlite_amalgamation}")
set(sqlite_generated "${x64arm_sqlite_source_BINARY_DIR}/guest-vfs")
file(MAKE_DIRECTORY "${sqlite_generated}")
string(APPEND sqlite_amalgamation "\n#include \"sqlite_guest_allocator.inc\"\n")
string(SHA256 sqlite_source_hash "${sqlite_amalgamation}")
set(sqlite_previous_hash "")
if(EXISTS "${sqlite_generated}/sqlite3.c")
  file(SHA256 "${sqlite_generated}/sqlite3.c" sqlite_previous_hash)
endif()
if(NOT sqlite_previous_hash STREQUAL sqlite_source_hash)
  file(WRITE "${sqlite_generated}/sqlite3.c" "${sqlite_amalgamation}")
endif()
unset(sqlite_amalgamation)
add_library(x64arm_sqlite STATIC "${sqlite_generated}/sqlite3.c")
target_include_directories(x64arm_sqlite PUBLIC "${sqlite_source}" PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../src/services")
target_compile_definitions(x64arm_sqlite PRIVATE SQLITE_OS_OTHER=1 SQLITE_THREADSAFE=1
  SQLITE_OMIT_LOAD_EXTENSION=1 SQLITE_ENABLE_COLUMN_METADATA=1 SQLITE_ENABLE_FTS5=1
  SQLITE_ENABLE_RTREE=1 SQLITE_ENABLE_DBSTAT_VTAB=1 SQLITE_ENABLE_PREUPDATE_HOOK=1 SQLITE_ENABLE_MEMORY_MANAGEMENT=1)
set_target_properties(x64arm_sqlite PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_VISIBILITY_PRESET hidden)
find_package(Threads REQUIRED)
target_link_libraries(x64arm_sqlite PRIVATE Threads::Threads)
target_link_libraries(x64arm_windows PRIVATE x64arm_sqlite)
