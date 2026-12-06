list(APPEND benches
  segment
)

# Optional coz (https://github.com/plasma-umass/coz) progress points. Found in
# the usual prefixes or ~/.local; pass -DCOZ_INCLUDE_DIR to override.
find_path(COZ_INCLUDE_DIR coz.h HINTS $ENV{HOME}/.local/include)

foreach(bench IN LISTS benches)
  add_executable(${bench} ${bench}.c)

  set_target_properties(
    ${bench}
    PROPERTIES
    C_STANDARD 11
  )

  target_link_libraries(
    ${bench}
    PRIVATE
      quickbit_static
  )

  if(COZ_INCLUDE_DIR)
    target_include_directories(${bench} PRIVATE ${COZ_INCLUDE_DIR})
    target_compile_definitions(${bench} PRIVATE HAVE_COZ)
    target_link_libraries(${bench} PRIVATE ${CMAKE_DL_LIBS})
  endif()
endforeach()
