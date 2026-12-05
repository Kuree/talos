#include "sv_vpi_user.h"
#include <stdio.h>

void inspect_interconnect(void) {
  vpiHandle link = vpi_handle_by_name("top.link", NULL);
  s_vpi_value result = {.format = vpiIntVal};
  vpi_get_value(link, &result);
  printf("interconnect=%d wire=%d value=%d\n",
         vpi_get(vpiNetType, link) == vpiInterconnect,
         vpi_get(vpiResolvedNetType, link) == vpiWire, result.value.integer);
  vpi_free_object(link);
}
