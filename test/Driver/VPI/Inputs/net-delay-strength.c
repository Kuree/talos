#include "sv_vpi_user.h"
#include <stdio.h>

void strengths(int now) {
  static const char *names[] = {"one", "gate", "charge"};
  vpi_printf("%2d:", now);
  for (int i = 0; i != 3; ++i) {
    char path[16];
    snprintf(path, sizeof(path), "top.%s", names[i]);
    s_vpi_value value = {.format = vpiStrengthVal};
    vpi_get_value(vpi_handle_by_name(path, 0), &value);
    if (vpi_chk_error(0)) {
      vpi_printf(" %s error", names[i]);
      continue;
    }
    const s_vpi_strengthval *strength = value.value.strength;
    vpi_printf(" %s %c %x/%x", names[i],
               strength->logic == vpi0   ? '0'
               : strength->logic == vpi1 ? '1'
               : strength->logic == vpiZ ? 'z'
                                         : 'x',
               strength->s0, strength->s1);
  }
  vpi_printf("\n");
}
