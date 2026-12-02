#include "sv_vpi_user.h"

int change_left_limits(void) {
  vpiHandle scope = vpi_handle_by_name("top.left", 0);
  if (!scope)
    return 1;
  vpiHandle checks = vpi_iterate(vpiTchk, scope);
  vpi_release_handle(scope);
  if (!checks)
    return 2;
  unsigned changed = 0;
  vpiHandle check;
  while ((check = vpi_scan(checks))) {
    int type = vpi_get(vpiTchkType, check);
    if (type == vpiWidth || type == vpiSetupHold) {
      s_vpi_time width[3] = {{.real = 5}, {.real = 6}, {.real = 7}};
      s_vpi_time setuphold[2] = {{.real = 2}, {.real = 8}};
      s_vpi_delay values = {.da = type == vpiWidth ? width : setuphold,
                            .no_of_delays = type == vpiWidth ? 1 : 2,
                            .time_type = vpiScaledRealTime,
                            .mtm_flag = type == vpiWidth};
      vpi_put_delays(check, &values);
      int status = vpi_chk_error(0);
      if (status == 0)
        ++changed;
    }
    vpi_release_handle(check);
  }
  return changed == 2 ? 0 : 3;
}
