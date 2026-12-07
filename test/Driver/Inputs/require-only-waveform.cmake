file(GLOB entries RELATIVE "${TRACE_DIR}" "${TRACE_DIR}/*")
if(NOT entries STREQUAL "waves.vcd")
  message(FATAL_ERROR "Expected only waves.vcd, found '${entries}'")
endif()
