# mmsim_set_warnings(<target>)
# Applies a strict warning set to a target (GCC / Clang / MSVC).
function(mmsim_set_warnings target)
  if(MSVC)
    set(warnings /W4 /permissive-)
    if(MMSIM_WARNINGS_AS_ERRORS)
      list(APPEND warnings /WX)
    endif()
  else()
    set(warnings
      -Wall
      -Wextra
      -Wpedantic
      -Wshadow
      -Wconversion
      -Wsign-conversion
      -Wold-style-cast
      -Wnon-virtual-dtor
      -Woverloaded-virtual
      -Wnull-dereference
      -Wdouble-promotion
      -Wimplicit-fallthrough
    )
    if(MMSIM_WARNINGS_AS_ERRORS)
      list(APPEND warnings -Werror)
    endif()
  endif()
  target_compile_options(${target} PRIVATE ${warnings})
endfunction()
