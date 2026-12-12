#include "vpi_user.h"

void deposit(void) {
  vpiHandle array = vpi_handle_by_name("top.w", 0);
  s_vpi_time when = {.type = vpiSimTime, .low = 1};
  s_vpi_value value = {.format = vpiIntVal, .value.integer = 1};
  for (int i = 0; i < 2; ++i) {
    vpiHandle word = vpi_handle_by_index(array, i);
    vpi_put_value(vpi_handle_by_index(word, 0), &value, &when,
                  i ? vpiPureTransportDelay : vpiNoDelay);
  }
}
