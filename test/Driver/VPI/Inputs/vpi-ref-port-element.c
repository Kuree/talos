#include "sv_vpi_user.h"
#include <stdio.h>

void inspect_port(const char *path) {
  vpiHandle module = vpi_handle_by_name((PLI_BYTE8 *)path, NULL);
  vpiHandle ports = vpi_iterate(vpiPort, module);
  vpiHandle port = vpi_scan(ports);
  vpiHandle low = vpi_handle(vpiLowConn, port);
  vpiHandle type = low ? vpi_handle(vpiTypespec, low) : NULL;
  s_vpi_value value = {.format = vpiBinStrVal};
  printf("%s direction=%s", path,
         vpi_get(vpiDirection, port) == vpiRef ? "ref" : "other");
  if (low) {
    printf(" low=%s", vpi_get_str(vpiType, low));
    printf(" %s size=%d", vpi_get_str(vpiFullName, low), vpi_get(vpiSize, low));
    printf(" typespec=%s", type ? vpi_get_str(vpiType, type) : "null");
    vpi_get_value(low, &value);
    printf(" value=%s", value.value.str);
  }
  puts(vpi_chk_error(NULL) ? " error" : "");
}
