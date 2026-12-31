#include "sv_vpi_user.h"
#include <stdio.h>

void terminals(void) {
  static const char *names[] = {"g0", "g1", "g2", "g3", "g5"};
  for (int i = 0; i != 5; ++i) {
    char path[16];
    snprintf(path, sizeof(path), "top.%s", names[i]);
    vpiHandle gate = vpi_handle_by_name(path, 0);
    vpiHandle terms = gate ? vpi_iterate(vpiPrimTerm, gate) : 0;
    vpiHandle output = terms ? vpi_scan(terms) : 0;
    s_vpi_value value = {.format = vpiScalarVal, .value.scalar = -1};
    if (output)
      vpi_get_value(output, &value);
    PLI_INT32 bit = value.value.scalar;
    vpi_printf("%s%s %s", i ? " " : "", names[i],
               vpi_chk_error(0) ? "error"
               : bit == vpi0    ? "0"
               : bit == vpi1    ? "1"
               : bit == vpiZ    ? "z"
                                : "x");
    if (terms)
      vpi_release_handle(terms);
  }
  vpi_printf("\n");
}
