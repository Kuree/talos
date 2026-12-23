#include "sv_vpi_user.h"

void access(void) {
  vpiHandle port = vpi_handle_by_name((PLI_BYTE8 *)"top.a.value", 0);
  s_vpi_value value = {vpiHexStrVal};
  vpi_get_value(port, &value);
  vpi_printf("%s size %d value %s\n", vpi_get_str(vpiType, port),
             (int)vpi_get(vpiSize, port), value.value.str);
  value.format = vpiIntVal;
  value.value.integer = 0x9c;
  vpi_put_value(port, &value, 0, vpiNoDelay);
}
