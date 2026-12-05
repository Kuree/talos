#include "sv_vpi_user.h"
#include <stdio.h>

static int value(vpiHandle handle) {
  if (!handle)
    return 0;
  s_vpi_value result = {.format = vpiIntVal};
  vpi_get_value(handle, &result);
  return result.value.integer;
}

static void printRange(vpiHandle type) {
  vpiHandle left = vpi_handle(vpiLeftRange, type);
  vpiHandle right = vpi_handle(vpiRightRange, type);
  printf("%d:%d", value(left), value(right));
}

void inspect_types(void) {
  vpiHandle signed_value = vpi_handle_by_name("top.signed_value", NULL);
  vpiHandle unsigned_value = vpi_handle_by_name("top.unsigned_value", NULL);
  printf("signed=%d unsigned=%d initializer=%d\n",
         vpi_get(vpiSigned, signed_value), vpi_get(vpiSigned, unsigned_value),
         value(vpi_handle(vpiExpr, signed_value)));

  vpiHandle color = vpi_handle_by_name("top.color", NULL);
  vpiHandle type = vpi_handle(vpiTypespec, color);
  vpiHandle alias = vpi_handle(vpiTypedefAlias, type);
  vpiHandle definition = vpi_handle(vpiTypedefAlias, alias);
  vpiHandle members = vpi_iterate(vpiEnumConst, type);
  vpiHandle declared = vpi_iterate(vpiEnumConst, definition);
  vpiHandle first = members ? vpi_scan(members) : NULL;
  vpiHandle second = members ? vpi_scan(members) : NULL;
  printf("enums distinct=%d alias=%s", !vpi_compare_objects(type, alias),
         vpi_get_str(vpiName, alias));
  if (first && second) {
    printf(" first=%s:%d", vpi_get_str(vpiName, first), value(first));
    printf(" second=%s:%d", vpi_get_str(vpiName, second), value(second));
    int same_first = declared && vpi_compare_objects(first, vpi_scan(declared));
    int same_second = declared && vpi_compare_objects(second, vpi_scan(declared));
    printf(" same_members=%d", same_first && same_second);
  }
  puts("");

  vpiHandle row = vpi_handle_by_name("top.row", NULL);
  vpiHandle row_type = vpi_handle(vpiTypespec, row);
  printf("row outer=");
  printRange(row_type);
  printf(" inner=");
  printRange(vpi_handle(vpiElemTypespec, row_type));
  puts("");
}
