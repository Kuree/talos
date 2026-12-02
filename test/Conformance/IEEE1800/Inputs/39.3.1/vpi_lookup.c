#include "sv_vpi_user.h"
#include <string.h>

static int count(vpiHandle scope, vpiHandle named, int *matches) {
  vpiHandle iterator = vpi_iterate(vpiAssertion, scope);
  *matches = 0;
  int assertions = 0;
  if (iterator)
    for (vpiHandle item; (item = vpi_scan(iterator)); ++assertions)
      if (named && vpi_compare_objects(item, named))
        ++*matches;
  return assertions;
}

int c37_find(const char *name) {
  vpiHandle named = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  vpiHandle top = vpi_handle_by_name("top", 0);
  vpiHandle child = vpi_handle_by_name("top.g.u", 0);
  vpiHandle scope = vpi_handle_by_name("top.g", 0);
  vpiHandle package = vpi_handle_by_name("checks::", 0);
  vpiHandle block = vpi_handle_by_name("top.explicit_block", 0);
  if (!named || !top || !child || !scope || !package ||
      (block && vpi_get(vpiType, block) == vpiAssert))
    return 0;
  int named_immediate = 0;
  vpiHandle iterator = vpi_iterate(vpiAssertion, top);
  if (iterator)
    for (vpiHandle item; (item = vpi_scan(iterator));) {
      const char *label = vpi_get_str(vpiName, item);
      if (label && strcmp(label, "immediate_site") == 0 &&
          vpi_get(vpiType, item) == vpiImmediateAssert) {
        vpiHandle condition = vpi_handle(vpiExpr, item);
        if (!condition || vpi_get(vpiType, condition) != vpiOperation)
          return 0;
        s_vpi_value value = {.format = vpiIntVal};
        vpi_get_value(condition, &value);
        if (value.value.integer != 1)
          return 0;
        ++named_immediate;
      }
    }
  int matches;
  return named_immediate == 1 && count(0, named, &matches) == 8 &&
         matches == 1 && count(top, named, &matches) == 6 && matches == 1 &&
         count(child, named, &matches) == 1 && matches == 0 &&
         count(scope, named, &matches) == 2 && matches == 0 &&
         count(package, named, &matches) == 1 && matches == 0;
}
