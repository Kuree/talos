#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 changed(p_cb_data callback) {
  printf("change t=%u value=%s\n", callback->time->low,
         callback->value->value.str);
  return 0;
}

void register_watch(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle assignments = vpi_iterate(vpiContAssign, top);
  vpiHandle rhs = vpi_handle(vpiRhs, vpi_scan(assignments));
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value value = {.format = vpiHexStrVal};
  s_cb_data watch = {.reason = cbValueChange, .cb_rtn = changed, .obj = rhs,
                     .time = &time, .value = &value};
  printf("registered=%d\n", vpi_get(vpiType, rhs) == vpiPartSelect &&
                           vpi_register_cb(&watch) != NULL);
}
