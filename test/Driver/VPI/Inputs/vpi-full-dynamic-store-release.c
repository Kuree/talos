#include "vpi_user.h"
#include <stddef.h>

static vpiHandle target(void) {
  return vpi_handle_by_name((PLI_BYTE8 *)"top.v", NULL);
}

// Puts `bits` to top.v with `flags`; returns 0, or -1 on a VPI error.
static int put(int bits, PLI_INT32 flags) {
  vpiHandle v = target();
  if (!v)
    return -1;
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = bits;
  vpi_put_value(v, &value, NULL, flags);
  vpi_release_handle(v);
  return vpi_chk_error(NULL) ? -1 : 0;
}

int force_v(int bits) { return put(bits, vpiForceFlag); }
int release_v(void) { return put(0, vpiReleaseFlag); }
int deposit_v(int bits) { return put(bits, vpiNoDelay); }

// The value of top.v as VPI reads it, or -1 if it has no handle.
int read_v(void) {
  vpiHandle v = target();
  if (!v)
    return -1;
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(v, &value);
  vpi_release_handle(v);
  return value.value.integer;
}
