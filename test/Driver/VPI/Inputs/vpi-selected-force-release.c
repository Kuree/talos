#include "sv_vpi_user.h"
#include <stdio.h>

static vpiHandle bit(void) {
  return vpi_handle_by_index(vpi_handle_by_name("top.driven", NULL), 0);
}

static vpiHandle part(void) {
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

static vpiHandle word(void) {
  return vpi_handle_by_index(vpi_handle_by_name("top.words", NULL), 1);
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

int force_selected(void) {
  return put(bit(), vpiForceFlag, 1) & put(part(), vpiForceFlag, 15) &
         put(word(), vpiForceFlag, 0xa3);
}

int release_selected(int bit_only) {
  if (bit_only)
    return put(bit(), vpiReleaseFlag, 0);
  return put(part(), vpiReleaseFlag, 0) & put(word(), vpiReleaseFlag, 0x52);
}
