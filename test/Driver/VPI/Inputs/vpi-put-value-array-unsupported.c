#include "sv_vpi_user.h"
#include <stddef.h>

int replace_slice(void) {
  vpiHandle array = vpi_handle_by_name("top.elems", NULL);
  if (!array)
    return 0;

  PLI_INT32 start[] = {1};
  PLI_INT32 data[] = {10, 20};
  s_vpi_arrayvalue value = {.format = vpiIntVal, .value.integers = data};
  vpi_put_value_array(array, &value, start, 2);

  s_vpi_error_info error = {0};
  PLI_INT32 level = vpi_chk_error(&error);
  if (error.message)
    vpi_printf("%s\n", error.message);
  return level == vpiError && error.level == vpiError;
}
