#include "sv_vpi_user.h"

// Replace the rise, fall and turn-off delays of the gate `name` (IEEE
// 1800-2023 38.32).
int put_gate_delays(const char *name, int rise, int fall, int turnoff) {
  vpiHandle gate = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  if (!gate)
    return 1;
  s_vpi_time times[3] = {{.type = vpiSimTime, .low = rise},
                         {.type = vpiSimTime, .low = fall},
                         {.type = vpiSimTime, .low = turnoff}};
  s_vpi_delay delays = {
      .da = times, .no_of_delays = 3, .time_type = vpiSimTime};
  vpi_put_delays(gate, &delays);
  int result = vpi_chk_error(0);
  vpi_release_handle(gate);
  return result;
}

// Replace the gate's delays with a two-delay rise and fall (IEEE 1800-2023
// 38.32); its turn-off delay becomes the lesser of the two (28.16).
int put_gate_rise_fall(const char *name, int rise, int fall) {
  vpiHandle gate = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  if (!gate)
    return 1;
  s_vpi_time times[2] = {{.type = vpiSimTime, .low = rise},
                         {.type = vpiSimTime, .low = fall}};
  s_vpi_delay delays = {
      .da = times, .no_of_delays = 2, .time_type = vpiSimTime};
  vpi_put_delays(gate, &delays);
  int result = vpi_chk_error(0);
  vpi_release_handle(gate);
  return result;
}
