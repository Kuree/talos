#include "sv_vpi_user.h"
#include <string.h>

static int count(vpiHandle scope, vpiHandle instance, vpiHandle named,
                 int *matches) {
  vpiHandle iterator = vpi_iterate(vpiAssertion, scope);
  *matches = 0;
  int assertions = 0;
  if (iterator)
    for (vpiHandle item; (item = vpi_scan(iterator)); ++assertions) {
      if (instance) {
        vpiHandle owner = vpi_handle(vpiInstance, item);
        if (!owner || !vpi_compare_objects(owner, instance))
          return -1;
        vpi_release_handle(owner);
      }
      if (named && vpi_compare_objects(item, named))
        ++*matches;
      vpi_release_handle(item);
    }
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
        // IEEE 1800-2023 37.55: the condition is the call checks::run().
        vpiHandle condition = vpi_handle(vpiExpr, item);
        vpiHandle callee =
            condition ? vpi_handle(vpiFunction, condition) : 0;
        const char *callee_name =
            callee ? vpi_get_str(vpiFullName, callee) : 0;
        if (!condition || vpi_get(vpiType, condition) != vpiFuncCall ||
            !callee_name || strcmp(callee_name, "checks::run") != 0)
          return 0;
        ++named_immediate;
      }
    }
  int matches;
  return named_immediate == 1 && count(0, 0, named, &matches) == 8 &&
         matches == 1 && count(top, top, named, &matches) == 6 &&
         matches == 1 && count(child, child, named, &matches) == 1 &&
         matches == 0 && count(scope, top, named, &matches) == 2 &&
         matches == 0 && count(package, package, named, &matches) == 1 &&
         matches == 0;
}
