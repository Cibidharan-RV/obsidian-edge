if(config STREQUAL "Debug")
  file(COPY "${bin}/clang_rt.asan_dynamic-x86_64.dll" DESTINATION "${dest}")
endif()
