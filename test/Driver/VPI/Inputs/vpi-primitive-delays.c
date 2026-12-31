#include "sv_vpi_user.h"

static int replace(char *name, int count, int rise, int fall, int turnoff) {
  vpiHandle gate = vpi_handle_by_name(name, 0);
  if (!gate)
    return 1;
  s_vpi_time times[3] = {{.low = rise}, {.low = fall}, {.low = turnoff}};
  s_vpi_delay delays = {
      .da = times, .no_of_delays = count, .time_type = vpiSimTime};
  vpi_put_delays(gate, &delays);
  int result = vpi_chk_error(0);
  vpi_release_handle(gate);
  return result;
}

int replace_gate_delays(void) {
  return replace("top.path_inst.g", 2, 8, 4, 0) ||
         replace("top.plain", 2, 5, 7, 0) ||
         replace("top.live_gate", 3, 2, 3, 6);
}
