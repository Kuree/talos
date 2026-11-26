#include "vpi_user.h"

// Prints every variable of the module and their count.
void probe(void) {
  vpiHandle module = vpi_handle_by_name("vpi_internal_state", 0);
  vpiHandle iterator = vpi_iterate(vpiReg, module);
  int count = 0;
  vpiHandle scanned;
  while (iterator && (scanned = vpi_scan(iterator)) != 0) {
    vpi_printf("reg %s\n", vpi_get_str(vpiName, scanned));
    ++count;
    vpi_release_handle(scanned);
  }
  vpi_printf("regs=%d\n", count);
  vpi_release_handle(module);
}
