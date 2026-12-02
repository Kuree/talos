#include "vpi_user.h"

#include <stdio.h>

// A non-context import, as UVM's uvm_dpi_get_next_arg_c is; IEEE 1800-2023
// H.9.5 exempts vpi_get_vlog_info from the context requirement.
void show_invocation(void) {
  s_vpi_vlog_info info;
  if (!vpi_get_vlog_info(&info)) {
    printf("vlog-info failed\n");
    return;
  }
  printf("argc=%d product=%s\n", info.argc, info.product);
  for (PLI_INT32 index = 1; index < info.argc; ++index)
    printf("arg%d=%s\n", index, info.argv[index]);
}
