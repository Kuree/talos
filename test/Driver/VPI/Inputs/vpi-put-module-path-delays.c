#include "sv_vpi_user.h"

#include <assert.h>
#include <stdio.h>

void put_path_delays(void) {
  vpiHandle dut = vpi_handle_by_name("top.dut", NULL);
  assert(dut);
  vpiHandle paths = vpi_iterate(vpiModPath, dut);
  assert(paths);
  vpiHandle path = vpi_scan(paths);
  assert(path && vpi_get(vpiType, path) == vpiModPath);

  s_vpi_time time = {.type = vpiSimTime, .low = 9};
  s_vpi_delay delay = {.da = &time, .no_of_delays = 1, .time_type = vpiSimTime};
  vpi_put_delays(path, &delay);
  s_vpi_error_info error = {0};
  PLI_INT32 level = vpi_chk_error(&error);
  printf("level=%d info=%d %s\n", (int)level, (int)error.level,
         error.message ? error.message : "(no message)");

  vpi_release_handle(path);
  vpi_release_handle(paths);
  vpi_release_handle(dut);
}
