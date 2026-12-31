#include <stddef.h>

#include "vpi_user.h"

static void put(const char *name, int value, int flag) {
  s_vpi_value put = {vpiIntVal, {0}};
  put.value.integer = value;
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, NULL), &put, NULL, flag);
}

void force_value(const char *name, int value) {
  put(name, value, vpiForceFlag);
}

void release_value(const char *name) { put(name, 0, vpiReleaseFlag); }

// Prints the names of the variables of `scope`.
void list_variables(const char *scope) {
  vpiHandle handle = vpi_handle_by_name((PLI_BYTE8 *)scope, NULL);
  vpiHandle variables = vpi_iterate(vpiVariables, handle);
  for (vpiHandle variable; variables && (variable = vpi_scan(variables));)
    vpi_printf((PLI_BYTE8 *)"variable %s\n", vpi_get_str(vpiName, variable));
}
