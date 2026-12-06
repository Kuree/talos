#include "sv_vpi_user.h"
#include <stdio.h>

static vpiHandle part_select(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle assignments = vpi_iterate(vpiContAssign, top);
  vpiHandle assignment;
  while ((assignment = vpi_scan(assignments))) {
    vpiHandle rhs = vpi_handle(vpiRhs, assignment);
    if (vpi_get(vpiType, rhs) == vpiPartSelect) {
      vpi_release_handle(assignments);
      return rhs;
    }
  }
  return NULL;
}

static int put(vpiHandle target, PLI_INT32 flags, PLI_INT32 expected) {
  if (!target)
    return 0;
  s_vpi_value value = {.format = vpiIntVal,
                       .value.integer = flags == vpiForceFlag ? expected : -1};
  vpi_put_value(target, &value, NULL, flags);
  s_vpi_error_info error;
  if (vpi_chk_error(&error)) {
    printf("VPI put error: %s\n", error.message);
    return 0;
  }
  return value.value.integer == expected;
}

int override_from_vpi(int release_only) {
  vpiHandle net = vpi_handle_by_name("top.selected_net", NULL);
  vpiHandle words = vpi_handle_by_name("top.words", NULL);
  PLI_INT32 flags = release_only ? vpiReleaseFlag : vpiForceFlag;
  int ok = put(vpi_handle_by_name("top.whole_var", NULL), flags,
               release_only ? 0x80 : 0xa5);
  ok &= put(vpi_handle_by_name("top.whole_net", NULL), flags,
            release_only ? 0x34 : 0xb6);
  ok &= put(vpi_handle_by_index(net, 0), flags, release_only ? 0 : 1);
  ok &= put(part_select(), flags, release_only ? 5 : 3);
  ok &= put(vpi_handle_by_index(words, 1), flags, release_only ? 0x9a : 0xd7);
  return ok;
}
