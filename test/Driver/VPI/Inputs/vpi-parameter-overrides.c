#include "sv_vpi_user.h"
#include <assert.h>
#include <stdio.h>

static vpiHandle find(char *name) {
  vpiHandle handle = vpi_handle_by_name(name, NULL);
  assert(handle);
  return handle;
}

static int integer(vpiHandle handle) {
  if (!handle)
    return -1;
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(handle, &value);
  return value.value.integer;
}

static double real(vpiHandle handle) {
  if (!handle)
    return -1.0;
  assert(vpi_get(vpiConstType, handle) == vpiRealConst);
  s_vpi_value value = {.format = vpiRealVal};
  vpi_get_value(handle, &value);
  return value.value.real;
}

static void values(const char *label, vpiHandle p, vpiHandle r) {
  printf("%s value=%d default=%d real=%g real-default=%g\n", label,
         integer(p), integer(vpi_handle(vpiExpr, p)), real(r),
         real(vpi_handle(vpiExpr, r)));
}

void probe(void) {
  vpiHandle named = find("top.named_i");
  vpiHandle named_p = find("top.named_i.P");
  vpiHandle named_r = find("top.named_i.R");
  vpiHandle ordered_p = find("top.ordered_i.P");
  assert(vpi_compare_objects(named_p, vpi_handle_by_name("P", named)));
  assert(vpi_get(vpiSize, named_p) == 32);
  assert(vpi_get(vpiSize, ordered_p) == 4);
  assert(vpi_handle(vpiTypespec, named_p) && vpi_handle(vpiTypespec, ordered_p));
  values("named", named_p, named_r);
  values("ordered", ordered_p, find("top.ordered_i.R"));

  vpiHandle type = find("top.named_i.T");
  int param_count = 0;
  vpiHandle iter = vpi_iterate(vpiParameter, named);
  for (vpiHandle p; iter && (p = vpi_scan(iter)); ++param_count)
    assert(vpi_compare_objects(p, named_p) || vpi_compare_objects(p, named_r) ||
           vpi_compare_objects(p, type));
  assert(param_count == 3);

  printf("type effective=%s", vpi_get_str(vpiType, vpi_handle(vpiTypespec, type)));
  printf(" default=%s\n", vpi_get_str(vpiType, vpi_handle(vpiExpr, type)));

  int named_rhs = -1, ordered_rhs = -1, assignments = 0;
  double real_rhs = -1.0;
  iter = vpi_iterate(vpiParamAssign, find("top"));
  for (vpiHandle a; iter && (a = vpi_scan(iter)); ++assignments) {
    vpiHandle lhs = vpi_handle(vpiLhs, a), rhs = vpi_handle(vpiRhs, a);
    assert(lhs);
    if (vpi_compare_objects(lhs, ordered_p)) {
      assert(!vpi_get(vpiConnByName, a));
      ordered_rhs = integer(rhs);
    } else {
      assert(vpi_get(vpiConnByName, a));
      if (vpi_compare_objects(lhs, named_p))
        named_rhs = integer(rhs);
      else if (vpi_compare_objects(lhs, named_r))
        real_rhs = real(rhs);
      else {
        assert(vpi_compare_objects(lhs, type));
        assert(rhs && vpi_get(vpiType, rhs) == vpiByteTypespec);
      }
    }
  }
  assert(assignments == 4);
  printf("named RHS=%d real RHS=%g ordered RHS=%d\n", named_rhs, real_rhs, ordered_rhs);
}
