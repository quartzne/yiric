function(yiri_push_pattern LIST_VAR PATTERN)
  set(_list "${${LIST_VAR}}")
  list(LENGTH _list _before)
  string(REPLACE ";" "\\;" _item "${PATTERN}")
  list(APPEND _list "${_item}")
  list(LENGTH _list _after)
  math(EXPR _want "${_before} + 1")
  if(NOT _after EQUAL _want)
    message(FATAL_ERROR
      "pattern list `${LIST_VAR}`: `${PATTERN}` did not become one list element "
      "(an empty pattern, or an unbalanced `[` / `]` that CMake's list syntax pairs with the next one)")
  endif()
  set(${LIST_VAR} "${_list}" PARENT_SCOPE)
endfunction()
